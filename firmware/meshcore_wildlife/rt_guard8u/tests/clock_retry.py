"""Offline proposal for initial time-sync retry intervals. All times are seconds."""

DAY = 24 * 60 * 60
FIRST = 5
ATTEMPT = 24   # two full 12-second waits in the conservative example
EXPIRY = 300
BACKOFF = (15, 30, 60, 120, 300, 900)


def next_delay(clock_valid, failed_attempts):
    if clock_valid:
        return DAY
    return BACKOFF[min(max(failed_attempts, 1), len(BACKOFF)) - 1]


def starts(clock_valid=False, duration=ATTEMPT, limit=DAY):
    start = FIRST
    failures = 0
    while start < limit:
        yield start
        failures += 1
        start += duration + next_delay(clock_valid, failures)


def simulate():
    times = list(starts())
    assert times[:5] == [5, 44, 98, 182, 326]
    assert next_delay(True, 2) == DAY
    assert next_delay(False, 40) == 900
    assert list(starts(True)) == [FIRST]
    assert len(list(starts(duration=0))) <= 102
    # Illustration only. Assume a failure at boot, continuous service after
    # second 60, and both association and NTP complete within the next 24 s.
    acquired = next(s for s in times if s >= 60) + ATTEMPT
    assert acquired == 122 and acquired < EXPIRY
    print('Clock model passed. Conservative request starts in seconds:', times[:5])
    print('With 24 s per unsuccessful attempt, first-day attempts:', len(times))


if __name__ == '__main__':
    simulate()
