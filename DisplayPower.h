#pragma once
#include <stdint.h>

// Pure display-off session decisions. No Windows API, input hook, timer or hardware access.
namespace displaypower {
constexpr uint64_t kManualSettleMs = 5000;
constexpr uint32_t kMaxReasserts = 10;
constexpr uint64_t kReassertQuietResetMs = 60000;
enum Phase { idle, settling, offRequested };

inline bool HasMouseAction(long dx, long dy, unsigned buttons) {
    return dx != 0 || dy != 0 || buttons != 0;
}
inline bool IsPhysicalInput(bool hasDeviceHandle) {
    return hasDeviceHandle;
}
inline bool After(uint32_t eventTick, uint32_t fence) {
    return (int32_t)(eventTick - fence) > 0;
}

struct Session {
    Phase phase = idle;
    uint32_t generation = 0;
    uint64_t due = 0;
    uint32_t inputFence = 0;
    uint32_t reassertCount = 0;
    uint64_t lastReassertAt = 0;
    uint32_t lastObservedInputTick = 0;
    bool manual = false;

    bool Active() const { return phase != idle; }
    bool OffRequested() const { return phase == offRequested; }
    bool Begin(uint64_t now, bool fromButton, bool inputReady) {
        if (Active() || !inputReady) return false;
        ++generation;
        manual = fromButton;
        phase = settling;
        due = now + (manual ? kManualSettleMs : 0);
        reassertCount = 0;
        lastReassertAt = 0;
        lastObservedInputTick = 0;
        return true;
    }
    bool Commit(uint64_t now, uint32_t lastInputTick) {
        if (phase != settling || now < due) return false;
        inputFence = lastInputTick;
        lastObservedInputTick = 0;
        phase = offRequested;
        return true;
    }
    bool CancelForInput(uint32_t idleMs, uint32_t threshold, bool manualDim) const {
        return phase == settling && !manual && !manualDim && idleMs < threshold;
    }
    bool AllowsWake(uint32_t eventTick, bool meaningful, bool isPhysical = true) {
        if (OffRequested() && meaningful && isPhysical && After(eventTick, inputFence)) {
            lastObservedInputTick = eventTick;
            return true;
        }
        return false;
    }
    bool ShouldReassertOff(uint32_t osDisplayState, uint64_t now = 0, uint32_t inputTick = 0) {
        if (!OffRequested() || osDisplayState != 1) return false;
        if (now != 0 && lastReassertAt != 0 && (now - lastReassertAt) > kReassertQuietResetMs) {
            reassertCount = 0;
        }
        if (reassertCount >= kMaxReasserts) return false;
        const uint32_t checkInput = (inputTick != 0) ? inputTick : lastObservedInputTick;
        if (checkInput != 0 && After(checkInput, inputFence)) return false;
        return true;
    }
    void NoteReassert(uint64_t now = 0) {
        if (reassertCount < kMaxReasserts) ++reassertCount;
        lastReassertAt = now;
    }
    void Cancel() {
        ++generation; // invalidates already-posted restore messages, including between sessions
        phase = idle;
        due = 0;
        manual = false;
        reassertCount = 0;
        lastReassertAt = 0;
        lastObservedInputTick = 0;
    }
};

inline bool Checks(int* count = nullptr) {
    int n = 0;
    bool ok = true;
    auto check = [&](bool value) { ++n; ok = value && ok; };
    Session s;
    check(!s.Active());
    check(!s.ShouldReassertOff(1));
    check(!s.Begin(100, true, false)); // no input subscription: never start a power request
    check(!s.Active() && s.generation == 0);
    check(s.Begin(100, true, true));
    const uint32_t first = s.generation;
    check(s.Active() && !s.OffRequested() && s.manual);
    check(s.due == 5100);
    check(!s.ShouldReassertOff(1));
    check(!s.CancelForInput(0, 60000, false)); // manual settling input is expected
    check(!s.Begin(200, true, true)); // a second click must not create another off request
    check(s.generation == first && s.due == 5100);
    check(!s.AllowsWake(1000, true)); // settling input neither cancels nor restarts the countdown
    check(!s.Commit(5099, 4800));
    check(s.Commit(5100, 4800));
    check(s.OffRequested());
    check(!s.Commit(5101, 4800)); // one command per session, never an off loop
    check(!s.ShouldReassertOff(0)); // OS off is expected
    check(!s.ShouldReassertOff(2)); // dimmed is not on
    check(s.ShouldReassertOff(1));  // OS wake with no user input is spurious!
    check(!s.ShouldReassertOff(1, 0, 4801)); // fresh input after fence must never reassert off
    check(s.ShouldReassertOff(1, 0, 4800)); // input at or before fence is spurious
    check(s.ShouldReassertOff(1, 0, 0)); // unknown input tick falls back to state check
    s.NoteReassert(5200);
    check(s.reassertCount == 1);
    check(s.ShouldReassertOff(1));
    for (uint32_t i = 1; i < kMaxReasserts; ++i) s.NoteReassert(5200 + i * 100);
    check(s.reassertCount == kMaxReasserts);
    check(!s.ShouldReassertOff(1)); // Budget exhausted, stops runaway loop
    // Test sliding quiet window reset:
    check(!s.ShouldReassertOff(1, 5200 + (kMaxReasserts - 1) * 100 + 10000)); // within 10s quiet: still exhausted
    check(s.ShouldReassertOff(1, 5200 + (kMaxReasserts - 1) * 100 + kReassertQuietResetMs + 1)); // quiet > 60s: resets!
    check(s.reassertCount == 0);
    // Exhaust again and test observed input wake blocking:
    for (uint32_t i = 0; i < kMaxReasserts; ++i) s.NoteReassert(100000 + i * 100);
    check(!s.ShouldReassertOff(1));
    check(!IsPhysicalInput(false));
    check(IsPhysicalInput(true));
    check(!s.AllowsWake(4799, true));
    check(!s.AllowsWake(4800, true));
    check(!s.AllowsWake(4801, false)); // zero-motion notifications cannot wake the app
    check(!s.AllowsWake(4801, true, false)); // synthetic input (hDevice == NULL) cannot wake
    check(s.AllowsWake(4801, true));
    check(s.lastObservedInputTick == 4801);
    check(!s.ShouldReassertOff(1)); // observed input blocks reassertion!
    s.Cancel();
    check(!s.Active() && !s.manual && s.generation != first);
    check(!s.ShouldReassertOff(1));
    check(s.reassertCount == 0);
    check(!s.AllowsWake(4802, true));
    check(!s.Commit(10000, 9000)); // queued timer after cancellation is harmless
    check(s.Begin(20000, false, true));
    check(s.due == 20000 && !s.manual);
    check(s.CancelForInput(0, 60000, false)); // automatic work loses to fresh input
    check(s.CancelForInput(59999, 60000, false));
    check(!s.CancelForInput(60000, 60000, false));
    check(!s.CancelForInput(0, 60000, true)); // manual dim's explicit second stage
    check(s.Commit(20000, 19000));
    check(s.AllowsWake(19001, true));
    check(!s.CancelForInput(0, 60000, false)); // a settled off session is not an idle decision
    s.Cancel();
    check(s.Begin(30000, true, true));
    s.Cancel(); // suspend, lock or disable during the manual countdown
    check(!s.Commit(35000, 34000));
    check(s.Begin(40000, false, true));
    check(s.Commit(40000, 0xfffffff0u));
    check(s.AllowsWake(0x10u, true)); // 32-bit Windows input timestamps wrap
    check(!s.AllowsWake(0xffffffefu, true));
    check(!HasMouseAction(0, 0, 0));
    check(HasMouseAction(1, 0, 0));
    check(HasMouseAction(0, -1, 0));
    check(HasMouseAction(0, 0, 1));
    // Repeated device chatter must neither wake nor generate another off command.
    for (int i = 0; i < 100; ++i) {
        check(!s.AllowsWake(0x20u + (uint32_t)i, false));
        check(!s.Commit(41000 + (uint64_t)i, 0x20u));
    }
    if (count) *count = n;
    return ok;
}
} // namespace displaypower
