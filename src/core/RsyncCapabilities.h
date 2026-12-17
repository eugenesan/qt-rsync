#pragma once

#include <QString>

namespace qt_rsync::core::capabilities {

// True when the executable supports --fuzzy-tree. Validate the option
// directly with `rsync --fuzzy-tree --help` rather than relying on the
// help text listing it; fall back to the normal help text only for unusual
// wrappers where combining the option with --help is rejected. --version
// reports the same number and protocol for patched and unpatched builds.
// Results are cached by resolved path + file identity; clearCache() is for
// tests and for a program replaced while the application is running.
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
// transfer. Key on that message rather than on the exit code alone: 12 is the
// usual ssh client code and 4 the daemon one, while other failures can also
// use those codes.
[[nodiscard]] bool isFuzzyTreeUnknownOption(int exitCode,
                                            const QString& stderrText);

}  // namespace qt_rsync::core::capabilities
