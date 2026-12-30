#pragma once

#include <QString>

namespace qt_rsync::core::capabilities {

struct FuzzyTreeCapabilities {
  bool tree = false;
  bool extended = false;
  bool link = false;
};

// Probe `--fuzzy-tree`, `--fuzzy-tree-extended` and `--fuzzy-tree-link`
// directly with `rsync --OPTION --help`; fall back to exact option tokens in
// the normal help text only for unusual wrappers. Results are cached by
// resolved path + file identity. --version reports the same number and
// protocol for patched and unpatched builds.
[[nodiscard]] FuzzyTreeCapabilities fuzzyTreeCapabilities(const QString& program);
// Compatibility wrapper for the plain tree support bit.
[[nodiscard]] bool supportsFuzzyTree(const QString& program);
// First line of `rsync --version`, e.g. "rsync  version 3.5.2  protocol
// version 33". Cached like the capability probe; empty when it cannot run.
[[nodiscard]] QString versionLine(const QString& program);
// Absolute path of the executable that would be run: PATH is searched for a
// bare name, an explicit path is made absolute. Unresolvable input is
// returned unchanged.
[[nodiscard]] QString resolvedProgram(const QString& program);
void clearCache();

// A remote receiver without the patch rejects the forwarded flag before any
// transfer. Returns the option name without leading "--" ("fuzzy-tree",
// "fuzzy-tree-extended" or "fuzzy-tree-link"), or an empty string. Key on
// that message rather than on the exit code alone: 12 is the usual ssh
// client code and 4 the daemon one, while other failures can also use those
// codes.
[[nodiscard]] QString rejectedFuzzyTreeOption(int exitCode,
                                              const QString& stderrText);
// Compatibility wrapper: true only for plain --fuzzy-tree rejections.
[[nodiscard]] bool isFuzzyTreeUnknownOption(int exitCode,
                                            const QString& stderrText);
// Upstream rsync 3.5.3 baseline --fuzzy-tree refuses receiver filters; treat
// that as lacking the extended implementation instead of falling back to a
// mode that ignores the request or fails around filters.
[[nodiscard]] bool fuzzyTreeBaselineFilterRefused(const QString& stderrText);

}  // namespace qt_rsync::core::capabilities
