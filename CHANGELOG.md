# Changelog

## 0.2.0 (2026-11-29)

Fixed
- After longer work, a program using the default 1% budget kept 59%
  of its freed memory resident while idle (1–88% across 12 runs). It
  now keeps 2.2% (1.3–31%).

Changed
- The learner measures the cost of page faults within each reuse of
  memory.
- The delay before release doubles only for pages that were free for
  that delay or longer before they were used again.

## 0.1.0 (2026-11-28)

- First release.
