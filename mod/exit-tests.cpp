#define WH_EDITING
#define WH_MOD
#define WH_MOD_ID L"native-exit-lifetime-test"
#include <windhawk_api.h>
#include "exit.h"
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace native {
using Status = winrt::Windows::Foundation::AsyncStatus;
void Check(bool value, char const *message) {
  if (!value)
    throw std::runtime_error(message);
}
void Pump(int milliseconds) {
  auto end = GetTickCount64() + milliseconds;
  do {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    Sleep(1);
  } while (GetTickCount64() < end);
}
struct CountCommand : winrt::implements<CountCommand, X::Input::ICommand> {
  int calls = 0;
  bool CanExecute(IInspectable const &) { return true; }
  void Execute(IInspectable const &) { ++calls; }
  winrt::event_token CanExecuteChanged(winrt::Windows::Foundation::EventHandler<IInspectable> const &) {
    return {};
  }
  void CanExecuteChanged(winrt::event_token const &) {}
};
// The native producer retains this action after cancellation. Any registered
// Completed delegate would therefore survive the page/registry teardown.
struct RetainedAction : winrt::implements<RetainedAction,
    winrt::Windows::Foundation::IAsyncAction, winrt::Windows::Foundation::IAsyncInfo> {
  Status status = Status::Started;
  int completedSetters = 0, cancels = 0, closes = 0;
  winrt::Windows::Foundation::AsyncActionCompletedHandler completed{nullptr};
  uint32_t Id() const { return 1; }
  Status Status() const { return status; }
  winrt::hresult ErrorCode() const { return S_OK; }
  void Cancel() { ++cancels; status = native::Status::Canceled; }
  void Close() { ++closes; }
  void GetResults() const {}
  void Completed(winrt::Windows::Foundation::AsyncActionCompletedHandler const &value) {
    ++completedSetters;
    completed = value;
  }
  winrt::Windows::Foundation::AsyncActionCompletedHandler Completed() const { return completed; }
  void Complete() {
    status = native::Status::Completed;
    if (completed)
      completed(*this, status);
  }
};
std::shared_ptr<exit_work::Operation> LastWork() {
  std::lock_guard lock(exit_work::mutex);
  return exit_work::threads.at(GetCurrentThreadId()).operations.back();
}
void ExitTests() {
  C::Grid page;
  BeginExitWork(page);
  {
    C::Button retainedBack;
    auto original = winrt::make_self<CountCommand>();
    retainedBack.Command(original.as<X::Input::ICommand>());
    C::ListView retainedOutput;
    retainedOutput.Items().Append(winrt::box_value(L"output A"));
    retainedOutput.Items().Append(winrt::box_value(L"output B"));
    retainedOutput.SelectedIndex(0);
    Journal layout, commands;
    layout.Save(retainedOutput, P::Selector::SelectedIndexProperty());
    retainedOutput.SelectedIndex(1);
    commands.Save(retainedBack, P::ButtonBase::CommandProperty());
    auto wrapper = winrt::make<DelayedCommand>(retainedBack.Command(), [](auto const &) {});
    auto weak = winrt::make_weak(wrapper);
    retainedBack.Command(wrapper);
    wrapper = nullptr;
    commands.Restore();
    CancelExitWork(page);
    layout.undo.clear();
    layout.saved.clear();
    Check(!weak.get(), "retained BackButton still owns a DLL command after Abandon");
    Check(retainedOutput.SelectedIndex() == 1, "Abandon changed output selection");
    retainedBack.Command().Execute(nullptr);
    Check(original->calls == 1, "retired BackButton lost its native command");
    std::puts("PASS: retained BackButton restores its command on Abandon without restoring output selection");
  }
  BeginExitWork(page);
  {
    int calls = 0, canceled = 0;
    auto capture = std::make_shared<int>(1);
    std::weak_ptr<int> weak = capture;
    AfterDelay(5000, [capture, &calls] { ++calls; }, page, [&] { ++canceled; });
    capture.reset();
    auto work = LastWork();
    auto retainedTimer = work->timer;
    Check(!weak.expired(), "pending delay lost its page capture prematurely");
    CancelExitWork(page);
    Check(weak.expired() && !work->tick && !work->timer, "cancel kept a timer delegate or navigation capture");
    retainedTimer.Interval(std::chrono::milliseconds(1));
    retainedTimer.Start();
    Pump(25);
    retainedTimer.Stop();
    work->Poll();
    work->Cancel();
    Check(calls == 0 && canceled == 1 && exit_work::Pending() == 0,
          "retained timer executed navigation or repeated cancellation");
    std::puts("PASS: canceled delay detaches its delegate and releases captures even if the native timer survives");
  }
  BeginExitWork(page);
  {
    int calls = 0;
    auto capture = std::make_shared<int>(1);
    std::weak_ptr<int> weak = capture;
    AfterRender([capture, &calls] { ++calls; }, page);
    capture.reset();
    auto work = LastWork();
    Check(bool(work->rendering) && !work->timer, "render phase was not registered before timer phase");
    CancelExitWork(page);
    Check(!work->rendering && weak.expired(), "partial render registration survived teardown");
    work->Poll();
    Check(calls == 0 && exit_work::Pending() == 0, "canceled render phase still ran navigation");
    std::puts("PASS: cancellation before the second render frame removes the global Rendering delegate");
  }
  BeginExitWork(page);
  {
    int calls = 0;
    auto producer = winrt::make_self<RetainedAction>();
    auto capture = std::make_shared<int>(1);
    std::weak_ptr<int> weak = capture;
    AfterAsync(producer.as<winrt::Windows::Foundation::IAsyncAction>(),
        [capture, &calls](auto) { ++calls; }, page);
    capture.reset();
    auto work = LastWork();
    CancelExitWork(page);
    Check(producer->completedSetters == 0 && producer->cancels == 1 && producer->closes == 1,
          "async work retained a Completed delegate or failed to cancel and close");
    Check(!work->action && !work->tick && weak.expired(), "canceled async work kept a DLL callback/capture");
    producer->Complete();
    Pump(25);
    Check(calls == 0 && exit_work::Pending() == 0, "late native async completion ran a canceled callback");
    std::puts("PASS: retained native async actions carry no DLL Completed delegates after cancellation");
  }
  {
    int calls = 0, canceled = 0;
    BeginExitWork(page);
    AfterDelay(5000, [&] { calls += 100; }, page);
    auto old = LastWork();
    CancelExitWork(page);
    BeginExitWork(page);
    AfterDelay(1, [&] { ++calls; }, page, [&] { ++canceled; });
    auto producer = winrt::make_self<RetainedAction>();
    AfterAsync(producer.as<winrt::Windows::Foundation::IAsyncAction>(),
        [&](auto status) { if (status == Status::Completed) ++calls; }, page);
    producer->Complete();
    Pump(100);
    old->Poll();
    Check(calls == 2 && canceled == 0 && exit_work::Pending() == 0,
          "reapplying settings with the same page blocked new work or revived old navigation");
    std::puts("PASS: a new generation of the same native page executes while retired work remains canceled");
  }
  {
    C::Grid other;
    BeginExitWork(page);
    BeginExitWork(other);
    int canceledOwner = 0, otherOwner = 0;
    AfterDelay(5000, [&] { ++canceledOwner; }, page);
    AfterDelay(1, [&] { ++otherOwner; }, other);
    CancelExitWork(page);
    Pump(50);
    Check(canceledOwner == 0 && otherOwner == 1 && exit_work::Pending() == 0,
          "retiring one page canceled or stranded another page's deferred work");
    std::puts("PASS: retiring one owner does not cancel another owner's live work");
  }
  {
    std::exception_ptr error;
    std::thread worker([&] {
      try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        Check(!winrt::Windows::System::DispatcherQueue::GetForCurrentThread(),
              "failure-path thread unexpectedly has a dispatcher queue");
        {
          auto producer = winrt::make_self<RetainedAction>();
          int fallback = 0, canceled = 0;
          AfterAsync(producer.as<winrt::Windows::Foundation::IAsyncAction>(),
              [&](auto status) { if (status == Status::Error) ++fallback; }, nullptr,
              [&] { ++canceled; });
          Check(fallback == 1 && canceled == 0 && exit_work::Pending() == 0 &&
                producer->cancels == 1 && producer->closes == 1,
                "timer setup failure suppressed the original navigation fallback");
          StopExitWork();
        }
        winrt::uninit_apartment();
      } catch (...) {
        error = std::current_exception();
      }
    });
    worker.join();
    if (error)
      std::rethrow_exception(error);
    std::puts("PASS: async timer setup failure releases the source and executes the error fallback once");
  }
  {
    BeginExitWork(page);
    C::Grid retainedHost, hidden;
    C::Border child;
    child.Opacity(.7);
    hidden.Children().Append(child);
    auto snapshot = std::make_shared<ExitSnapshot>();
    snapshot->host = winrt::make_weak(retainedHost);
    snapshot->hide = winrt::make_weak<X::FrameworkElement>(hidden);
    snapshot->box = C::Grid();
    retainedHost.Children().Append(snapshot->box);
    snapshot->resized = snapshot->box.SizeChanged(winrt::auto_revoke, [](auto &&, auto &&) {});
    int calls = 0;
    snapshot->proceed = [&] { ++calls; };
    snapshot->Hide();
    Check(child.Opacity() == 0, "snapshot did not hide the leaving page");
    AfterRender([snapshot] { snapshot->Navigate(); }, page, [snapshot] { snapshot->Cancel(); });
    CancelExitWork(page);
    snapshot->Navigate();
    snapshot->FinishFade();
    Check(calls == 0 && !snapshot->resized && retainedHost.Children().Size() == 0 &&
          std::abs(child.Opacity() - .7) < .001, "snapshot cancel left an overlay, event or hidden native content");
    std::puts("PASS: canceling a pending snapshot removes its overlay and restores the leaving page opacity");
  }
  {
    BeginExitWork(page);
    int calls = 0, canceled = 0;
    AfterDelay(5000, [&] { ++calls; }, page, [&] { ++canceled; });
    AfterRender([&] { ++calls; }, page, [&] { ++canceled; });
    auto producer = winrt::make_self<RetainedAction>();
    AfterAsync(producer.as<winrt::Windows::Foundation::IAsyncAction>(),
        [&](auto) { ++calls; }, page, [&] { ++canceled; });
    StopExitWork();
    BeginExitWork(page);
    AfterDelay(1, [&] { ++calls; }, page, [&] { ++canceled; });
    producer->Complete();
    Pump(30);
    Check(calls == 0 && canceled == 4 && exit_work::Pending() == 0,
          "thread teardown left queued work or allowed a retired lifecycle to reopen");
    Check(!exit_work::threads.contains(GetCurrentThreadId()),
          "thread teardown retained a WinRT-owning record or its buffers");
    std::puts("PASS: thread teardown removes every source and rejects new deferred work");
  }
}
} // namespace native
int main() {
  try {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    auto xaml = winrt::Windows::UI::Xaml::Hosting::WindowsXamlManager::InitializeForCurrentThread();
    native::ExitTests();
    std::fflush(stdout);
    xaml.Close();
    return 0;
  } catch (winrt::hresult_error const &error) {
    std::printf("FAIL: Windows XAML test error 0x%08X\n", unsigned(error.code().value));
  } catch (std::exception const &error) {
    std::printf("FAIL: %s\n", error.what());
  }
  std::fflush(stdout);
  return 1;
}
