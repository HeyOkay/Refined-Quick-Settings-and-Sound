#pragma once
#include "common.h"
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.System.h>
namespace native {
// A retired picker can keep its own parent alive through the list's inherited
// DataContext binding. Break the button -> flyout edge only. Reparenting the
// native list or changing its binding can change the selected audio device.
inline void DetachRetiredPicker(C::Button const &button, C::Flyout const &flyout) noexcept {
  try {
    if (button && flyout && button.Flyout() == flyout)
      button.Flyout(nullptr);
  } catch (...) {
    Wh_Log(L"Retired picker detach failed: %08X", winrt::to_hresult());
  }
}

// Hiding the page being left (Quick Settings on the way to Sound, Sound on the
// way back): opacity 1 -> 0 in 200 ms, decelerating; the shell's entrance of
// the new page stays as it is.
// The shell shows the leaving page as its own copy (IDuplicateVisual), which
// the mod cannot animate or move. So the button's command is wrapped: on
// Execute the page is rendered once (RenderTargetBitmap), the picture is laid
// over the panel, the page is made transparent (so the shell's copy shows
// nothing), the original command runs, and the picture fades in composition.
// The picture is bottom-aligned in RootGrid: the panel grows and shrinks from
// its bottom edge, so it stays where it was on screen while the panel's height
// changes. It hangs from a zero-height Canvas, so it never takes part in
// layout, and is clipped to RootGrid.
// The shell takes its copy from what XAML last rendered, so the page is made
// transparent in XAML and the command runs only after a frame with that state
// (and the picture) has been rendered. For Sound the copied element is L2Frame,
// the parent of the page; for Quick Settings it is L1Grid itself and the
// shell's fade starts the copy at full opacity, so for a panel its children
// are made transparent instead (Quick Settings restores them when shown).
inline void HideNow(X::UIElement const &e) {
  if (!e)
    return;
  if (auto panel = e.try_as<C::Panel>()) {
    for (auto const &child : panel.Children())
      child.Opacity(0);
    return;
  }
  e.Opacity(0);
}
// All deferred work is owned by the UI thread's lifecycle. No dispatcher
// queue closure or async Completed delegate may outlive that lifecycle.
namespace exit_work {
using Status = winrt::Windows::Foundation::AsyncStatus;
using Action = winrt::Windows::Foundation::IAsyncAction;
struct Operation;
struct Owner {
  winrt::weak_ref<X::FrameworkElement> element;
  uint64_t generation = 1;
  bool retired = false;
};
struct Thread {
  bool closed = false;
  std::map<void *, Owner> owners;
  std::vector<std::shared_ptr<Operation>> operations;
};
inline std::mutex mutex;
// As with Runtime, unreachable UI work must not be destroyed on the loader's
// thread at process shutdown. StopExitWork releases reachable WinRT state on
// its owning UI thread; the remaining closed records contain no WinRT values.
[[clang::no_destroy]] inline std::map<DWORD, Thread> threads;
// Scalar tombstones can be destroyed on the loader thread; WinRT-owning
// records are erased on their UI thread instead of retaining empty buffers.
inline std::set<DWORD> closedThreads;
inline void *Identity(X::FrameworkElement const &element) {
  return element ? element.as<::IUnknown>().get() : nullptr;
}
inline bool Allowed(DWORD thread, void *owner, uint64_t generation) {
  if (stopping)
    return false;
  std::lock_guard lock(mutex);
  if (closedThreads.contains(thread))
    return false;
  auto it = threads.find(thread);
  if (it == threads.end() || it->second.closed)
    return false;
  if (!owner)
    return true;
  auto found = it->second.owners.find(owner);
  return found != it->second.owners.end() && !found->second.retired &&
         found->second.generation == generation;
}
inline bool Accepts(X::FrameworkElement const &owner) {
  if (stopping)
    return false;
  auto id = Identity(owner);
  std::lock_guard lock(mutex);
  if (closedThreads.contains(GetCurrentThreadId()))
    return false;
  auto it = threads.find(GetCurrentThreadId());
  if (it == threads.end())
    return true;
  if (it->second.closed)
    return false;
  auto found = it->second.owners.find(id);
  return found == it->second.owners.end() || !found->second.retired ||
         !found->second.element.get();
}
inline void Forget(Operation *operation, DWORD thread) {
  std::lock_guard lock(mutex);
  auto it = threads.find(thread);
  if (it == threads.end())
    return;
  auto &pending = it->second.operations;
  std::erase_if(pending, [operation](auto const &value) { return value.get() == operation; });
}
struct Operation : std::enable_shared_from_this<Operation> {
  enum class Kind { Delay, Render, Async } kind;
  DWORD thread = GetCurrentThreadId();
  void *owner = nullptr;
  uint64_t generation = 0;
  winrt::weak_ref<X::FrameworkElement> element;
  bool done = false;
  int frames = 0;
  std::function<void(Status)> next;
  std::function<void()> onCancel;
  Action action{nullptr};
  winrt::Windows::System::DispatcherQueueTimer timer{nullptr};
  winrt::Windows::System::DispatcherQueueTimer::Tick_revoker tick;
  M::CompositionTarget::Rendering_revoker rendering;
  explicit Operation(Kind value) : kind(value) {}
  bool CanRun() {
    return Allowed(thread, owner, generation) && (!owner || element.get());
  }
  void ReleaseSources() noexcept {
    rendering.revoke();
    tick.revoke();
    if (timer) {
      try { timer.Stop(); } catch (...) {}
      timer = nullptr;
    }
    if (action) {
      try {
        if (action.Status() == Status::Started)
          action.Cancel();
      } catch (...) {}
      try { action.Close(); } catch (...) {}
      action = nullptr;
    }
  }
  void Cancel() {
    auto keep = shared_from_this();
    if (done)
      return;
    done = true;
    ReleaseSources();
    auto cleanup = std::move(onCancel);
    next = {};
    Forget(this, thread);
    if (cleanup)
      try { cleanup(); } catch (...) { Wh_Log(L"Deferred exit cleanup: %08X", winrt::to_hresult()); }
  }
  void Finish(Status status) {
    auto keep = shared_from_this();
    if (done)
      return;
    if (!CanRun()) {
      Cancel();
      return;
    }
    done = true;
    ReleaseSources();
    auto run = std::move(next);
    auto cleanup = std::move(onCancel);
    Forget(this, thread);
    if (CanRun()) {
      if (run)
        run(status);
    } else if (cleanup) {
      cleanup();
    }
  }
  void Poll() noexcept {
    try {
      if (done)
        return;
      if (!CanRun()) {
        Cancel();
        return;
      }
      if (kind == Kind::Async) {
        auto status = action.Status();
        if (status == Status::Started)
          return;
        Finish(status);
      } else {
        Finish(Status::Completed);
      }
    } catch (...) {
      try { Cancel(); } catch (...) {}
    }
  }
  void StartTimer(int milliseconds, bool repeating = false) {
    auto queue = winrt::Windows::System::DispatcherQueue::GetForCurrentThread();
    if (!queue)
      throw winrt::hresult_error(E_FAIL);
    timer = queue.CreateTimer();
    timer.Interval(std::chrono::milliseconds(std::max(1, milliseconds)));
    timer.IsRepeating(repeating);
    auto weak = weak_from_this();
    tick = timer.Tick(winrt::auto_revoke, [weak](auto &&, auto &&) {
      if (auto work = weak.lock())
        work->Poll();
    });
    timer.Start();
  }
  void StartRender() {
    auto weak = weak_from_this();
    rendering = M::CompositionTarget::Rendering(winrt::auto_revoke,
        [weak](auto &&, auto &&) {
          if (auto work = weak.lock()) {
            try {
              if (!work->CanRun()) {
                work->Cancel();
              } else if (++work->frames == 2) {
                work->rendering.revoke();
                // A revocable timer runs outside Rendering without leaving a
                // DLL-owned TryEnqueue closure in the dispatcher queue.
                work->StartTimer(1);
              }
            } catch (...) {
              try { work->Finish(Status::Error); } catch (...) { work->Cancel(); }
            }
          }
        });
  }
  ~Operation() { ReleaseSources(); }
};
inline bool Track(std::shared_ptr<Operation> const &work, X::FrameworkElement const &owner) {
  work->owner = Identity(owner);
  work->element = winrt::make_weak(owner);
  std::lock_guard lock(mutex);
  if (stopping || closedThreads.contains(work->thread))
    return false;
  auto &thread = threads[work->thread];
  if (work->owner) {
    auto &entry = thread.owners[work->owner];
    if (!entry.element.get()) {
      entry.element = winrt::make_weak(owner);
      entry.retired = false;
      ++entry.generation;
    }
    if (entry.retired)
      return false;
    work->generation = entry.generation;
  }
  thread.operations.push_back(work);
  return true;
}
inline std::shared_ptr<Operation> Make(Operation::Kind kind,
                                      std::function<void(Status)> next,
                                      std::function<void()> onCancel = {}) {
  auto work = std::make_shared<Operation>(kind);
  work->next = std::move(next);
  work->onCancel = std::move(onCancel);
  return work;
}
inline size_t Pending() {
  std::lock_guard lock(mutex);
  auto it = threads.find(GetCurrentThreadId());
  return it == threads.end() ? 0 : it->second.operations.size();
}
} // namespace exit_work
inline void CancelExitWork(X::FrameworkElement const &owner) {
  if (!owner)
    return;
  auto id = exit_work::Identity(owner);
  std::vector<std::shared_ptr<exit_work::Operation>> pending;
  {
    std::lock_guard lock(exit_work::mutex);
    if (exit_work::closedThreads.contains(GetCurrentThreadId()))
      return;
    auto &thread = exit_work::threads[GetCurrentThreadId()];
    if (thread.closed)
      return;
    auto &entry = thread.owners[id];
    entry.element = winrt::make_weak(owner);
    entry.retired = true;
    for (auto const &work : thread.operations)
      if (work->owner == id)
        pending.push_back(work);
  }
  for (auto const &work : pending)
    work->Cancel();
}
inline void BeginExitWork(X::FrameworkElement const &owner) {
  if (!owner || stopping)
    return;
  CancelExitWork(owner);
  std::lock_guard lock(exit_work::mutex);
  if (exit_work::closedThreads.contains(GetCurrentThreadId()))
    return;
  auto &thread = exit_work::threads[GetCurrentThreadId()];
  if (thread.closed)
    return;
  // Keep the cancellation marker while the shell still holds the old page.
  // Once its weak reference expires no work can run against that instance.
  std::erase_if(thread.owners, [](auto const &item) {
    return item.second.retired && !item.second.element.get();
  });
  auto &entry = thread.owners[exit_work::Identity(owner)];
  ++entry.generation;
  entry.retired = false;
}
inline void StopExitWork() {
  std::vector<std::shared_ptr<exit_work::Operation>> pending;
  {
    std::lock_guard lock(exit_work::mutex);
    exit_work::closedThreads.insert(GetCurrentThreadId());
    auto &thread = exit_work::threads[GetCurrentThreadId()];
    thread.closed = true;
    pending.swap(thread.operations);
  }
  for (auto const &work : pending)
    work->Cancel();
  {
    std::lock_guard lock(exit_work::mutex);
    exit_work::threads.erase(GetCurrentThreadId());
  }
}
inline void AfterRender(std::function<void()> next, X::FrameworkElement const &owner = nullptr,
                        std::function<void()> onCancel = {}) {
  auto work = exit_work::Make(exit_work::Operation::Kind::Render,
      [next = std::move(next)](auto) { next(); }, std::move(onCancel));
  if (!exit_work::Track(work, owner)) {
    work->Cancel();
    return;
  }
  try { work->StartRender(); } catch (...) { work->Finish(exit_work::Status::Error); }
}
inline void AfterDelay(int ms, std::function<void()> next,
                       X::FrameworkElement const &owner = nullptr,
                       std::function<void()> onCancel = {}) {
  auto work = exit_work::Make(exit_work::Operation::Kind::Delay,
      [next = std::move(next)](auto) { next(); }, std::move(onCancel));
  if (!exit_work::Track(work, owner)) {
    work->Cancel();
    return;
  }
  try { work->StartTimer(ms); } catch (...) { work->Finish(exit_work::Status::Error); }
}
inline void AfterAsync(winrt::Windows::Foundation::IAsyncAction const &action,
                       std::function<void(winrt::Windows::Foundation::AsyncStatus)> next,
                       X::FrameworkElement const &owner = nullptr,
                       std::function<void()> onCancel = {}) {
  auto work = exit_work::Make(exit_work::Operation::Kind::Async,
                             std::move(next), std::move(onCancel));
  work->action = action;
  if (!exit_work::Track(work, owner)) {
    work->Cancel();
    return;
  }
  try { work->StartTimer(16, true); } catch (...) { work->Finish(exit_work::Status::Error); }
}
// Fades an element's visual to 0 (composition, independent of the UI thread);
// ShowAgain gives it its opacity back.
inline void FadeOutNow(X::UIElement const &e, int ms) {
  try {
    auto v = X::Hosting::ElementCompositionPreview::GetElementVisual(e);
    auto c = v.Compositor();
    auto a = c.CreateScalarKeyFrameAnimation();
    using winrt::Windows::Foundation::Numerics::float2;
    a.InsertKeyFrame(0, 1);
    a.InsertKeyFrame(1, 0, c.CreateCubicBezierEasingFunction(float2{0, 0}, float2{0, 1}));
    a.Duration(std::chrono::milliseconds(ms));
    v.StartAnimation(L"Opacity", a);
  } catch (...) {
  }
}
inline void ShowAgain(X::UIElement const &e) {
  if (!e)
    return;
  try {
    auto v = X::Hosting::ElementCompositionPreview::GetElementVisual(e);
    v.StopAnimation(L"Opacity");
    v.Opacity(1);
  } catch (...) {
  }
}
struct DelayedCommand : winrt::implements<DelayedCommand, X::Input::ICommand> {
  X::Input::ICommand original;
  std::function<void(IInspectable const &)> run;
  DelayedCommand(X::Input::ICommand o, std::function<void(IInspectable const &)> r)
      : original(std::move(o)), run(std::move(r)) {}
  bool CanExecute(IInspectable const &p) { return !stopping && original.CanExecute(p); }
  void Execute(IInspectable const &p) {
    if (!stopping)
      run(p);
  }
  winrt::event_token
  CanExecuteChanged(winrt::Windows::Foundation::EventHandler<IInspectable> const &h) {
    return original.CanExecuteChanged(h);
  }
  void CanExecuteChanged(winrt::event_token const &t) noexcept {
    try {
      original.CanExecuteChanged(t);
    } catch (...) {
    }
  }
};
constexpr int exitDuration = 200;
inline winrt::Windows::UI::Composition::CompositionEasingFunction
ExitEasing(winrt::Windows::UI::Composition::Compositor const &c) {
  using winrt::Windows::Foundation::Numerics::float2;
  return c.CreateCubicBezierEasingFunction(float2{0, 0}, float2{0, 1});
}
// snapshot: element rendered and laid over (L1Grid, L2Frame); hide: element
// made transparent before the shell takes its copy (L1Grid, the Sound page).
struct ExitSnapshot : std::enable_shared_from_this<ExitSnapshot> {
  winrt::weak_ref<X::FrameworkElement> snapshot, hide, owner;
  winrt::weak_ref<C::Grid> host;
  M::Imaging::RenderTargetBitmap natural{nullptr}, twice{nullptr};
  C::Grid box{nullptr};
  X::FrameworkElement::SizeChanged_revoker resized;
  Journal hidden;
  std::function<void()> proceed;
  bool active = true, navigated = false, fadeDone = false;
  void RemovePicture() noexcept {
    resized.revoke();
    if (box) {
      try {
        auto visual = X::Hosting::ElementCompositionPreview::GetElementVisual(box);
        visual.StopAnimation(L"Opacity");
      } catch (...) {}
      try {
        // The visual parent can still be null before the first layout pass.
        auto parent = host.get().try_as<C::Panel>();
        if (!parent)
          parent = Parent(box).try_as<C::Panel>();
        if (parent) {
          uint32_t index;
          if (parent.Children().IndexOf(box, index))
            parent.Children().RemoveAt(index);
        }
      } catch (...) {}
      box = nullptr;
    }
  }
  void Cancel() noexcept {
    if (!active)
      return;
    active = false;
    proceed = {};
    RemovePicture();
    hidden.Restore();
    natural = nullptr;
    twice = nullptr;
  }
  void CompleteHide() {
    if (navigated && fadeDone) {
      hidden.undo.clear();
      hidden.saved.clear();
    }
  }
  void Navigate() {
    if (!active || navigated)
      return;
    navigated = true;
    auto run = std::move(proceed);
    if (run)
      run();
    CompleteHide();
  }
  void FinishFade() {
    if (!active)
      return;
    fadeDone = true;
    RemovePicture();
    CompleteHide();
  }
  void Hide() {
    if (auto target = hide.get()) {
      if (auto panel = target.try_as<C::Panel>()) {
        for (auto const &child : panel.Children())
          hidden.Save(child, X::UIElement::OpacityProperty());
      } else {
        hidden.Save(target, X::UIElement::OpacityProperty());
      }
      HideNow(target);
    }
  }
  void Show(M::Imaging::RenderTargetBitmap const &bitmap, int pw, int ph,
            winrt::Windows::Foundation::AsyncStatus status) {
    if (!active)
      return;
    auto target = snapshot.get();
    auto parent = host.get();
    if (status != winrt::Windows::Foundation::AsyncStatus::Completed || !target || !parent) {
      Navigate();
      return;
    }
    try {
      auto at = target.TransformToVisual(parent).TransformPoint({0, 0});
      double width = target.ActualWidth(), height = target.ActualHeight();
      double bottom = parent.ActualHeight() - (at.Y + height);
      box = C::Grid();
      box.IsHitTestVisible(false);
      C::Canvas::SetZIndex(box, 1000);
      C::Grid::SetRowSpan(box, std::max(1u, parent.RowDefinitions().Size()));
      C::Grid::SetColumnSpan(box, std::max(1u, parent.ColumnDefinitions().Size()));
      auto root = target.XamlRoot();
      double scale = root ? root.RasterizationScale() : 1.;
      C::Image image;
      image.Source(bitmap);
      image.Stretch(M::Stretch::Fill);
      image.Width(pw > 0 ? pw / scale : width);
      image.Height(ph > 0 ? ph / scale : height);
      C::Canvas anchor;
      anchor.Height(0);
      anchor.VerticalAlignment(X::VerticalAlignment::Bottom);
      anchor.Margin({0, 0, 0, bottom});
      C::Canvas::SetLeft(image, at.X);
      C::Canvas::SetTop(image, -height);
      anchor.Children().Append(image);
      box.Children().Append(anchor);
      M::RectangleGeometry clip;
      clip.Rect({0, 0, float(parent.ActualWidth()), float(parent.ActualHeight())});
      box.Clip(clip);
      auto weakClip = winrt::make_weak(clip);
      resized = box.SizeChanged(winrt::auto_revoke, [weakClip](auto &&, X::SizeChangedEventArgs const &args) {
        if (auto value = weakClip.get())
          value.Rect({0, 0, args.NewSize().Width, args.NewSize().Height});
      });
      parent.Children().Append(box);
      Hide();
      auto self = shared_from_this();
      auto scope = owner.get();
      AfterRender([self] { self->Navigate(); }, scope, [self] { self->Cancel(); });
      if (!active)
        return;
      auto visual = X::Hosting::ElementCompositionPreview::GetElementVisual(box);
      auto compositor = visual.Compositor();
      auto fade = compositor.CreateScalarKeyFrameAnimation();
      fade.InsertKeyFrame(0, 1);
      fade.InsertKeyFrame(1, 0, ExitEasing(compositor));
      fade.Duration(std::chrono::milliseconds(exitDuration));
      visual.StartAnimation(L"Opacity", fade);
      AfterDelay(exitDuration, [self] { self->FinishFade(); }, scope, [self] { self->Cancel(); });
    } catch (...) {
      Wh_Log(L"ExitSnapshotError %08X", winrt::to_hresult());
      RemovePicture();
      Navigate();
    }
  }
  void NaturalRendered(winrt::Windows::Foundation::AsyncStatus status) {
    if (!active)
      return;
    if (status != winrt::Windows::Foundation::AsyncStatus::Completed) {
      Show(natural, 0, 0, status);
      return;
    }
    int pw = 0, ph = 0;
    try {
      pw = natural.PixelWidth();
      ph = natural.PixelHeight();
    } catch (...) {
      Show(natural, 0, 0, winrt::Windows::Foundation::AsyncStatus::Error);
      return;
    }
    auto target = snapshot.get();
    if (status != winrt::Windows::Foundation::AsyncStatus::Completed || !target || pw <= 0 || ph <= 0) {
      Show(natural, pw, ph, status);
      return;
    }
    try {
      twice = M::Imaging::RenderTargetBitmap();
      auto self = shared_from_this();
      AfterAsync(twice.RenderAsync(target, pw * 2, ph * 2),
          [self, pw, ph, status](auto second) {
            if (self->active && second == winrt::Windows::Foundation::AsyncStatus::Completed &&
                self->twice.PixelWidth() > pw)
              self->Show(self->twice, pw, ph, second);
            else if (self->active)
              self->Show(self->natural, pw, ph, status);
          }, owner.get(), [self] { self->Cancel(); });
    } catch (...) {
      Show(natural, pw, ph, status);
    }
  }
  ~ExitSnapshot() { Cancel(); }
};
inline void ExitWithSnapshot(X::FrameworkElement const &snapshot, X::FrameworkElement const &hide,
                             std::function<void()> proceed,
                             X::FrameworkElement const &owner = nullptr) {
  if (!exit_work::Accepts(owner ? owner : hide))
    return;
  auto host = Parent(snapshot).try_as<C::Grid>();
  if (!host || snapshot.ActualHeight() < 1 || snapshot.ActualWidth() < 1) {
    proceed();
    return;
  }
  auto state = std::make_shared<ExitSnapshot>();
  state->snapshot = winrt::make_weak(snapshot);
  state->hide = winrt::make_weak(hide);
  state->host = winrt::make_weak(host);
  state->owner = winrt::make_weak(owner ? owner : hide);
  state->proceed = std::move(proceed);
  state->natural = M::Imaging::RenderTargetBitmap();
  try {
    AfterAsync(state->natural.RenderAsync(snapshot),
        [state](auto status) { state->NaturalRendered(status); }, owner ? owner : hide,
        [state] { state->Cancel(); });
  } catch (...) {
    Wh_Log(L"ExitSnapshotError %08X", winrt::to_hresult());
    state->Navigate();
  }
}
// The wrapper's Execute; with animations off the command runs at once.
inline void Leave(X::FrameworkElement const &snapshot, X::FrameworkElement const &hide,
                  X::Input::ICommand const &original, IInspectable const &parameter,
                  X::FrameworkElement const &owner = nullptr) {
  if (!exit_work::Accepts(owner ? owner : hide))
    return;
  auto proceed = [original, parameter] {
    try {
      original.Execute(parameter);
    } catch (...) {
    }
  };
  if (winrt::Windows::UI::ViewManagement::UISettings().AnimationsEnabled()) {
    ExitWithSnapshot(snapshot, hide, proceed, owner);
    return;
  }
  proceed();
}
} // namespace native
