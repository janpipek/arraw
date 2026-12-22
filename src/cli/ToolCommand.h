#pragma once

#include "Cli.h"

#include <QtCore/qcontainerfwd.h>

#include <iosfwd>

namespace arraw::cli {

/// @brief Lists, shows and runs external tools on frames (ADR 063).
///
/// `arraw-cli tool list`, `tool show NAME` and `tool run NAME FILE…`, each with `--config-dir
/// DIR`. `list` prints the tools, one per line, the built-in ones marked, with the frame modes each
/// accepts and its default; the programs a tool needs that are not found, and the entries of the
/// file that cannot be used, go to stderr. `show` prints the tool as an entry of the tools file.
/// `run` hands the inputs over as frames in a mode (`--mode`, else the tool's default), runs the
/// tool's steps, imports the result beside the first input, following the reference (`--reference`,
/// else the first), and prints its path on stdout; progress and notices go to stderr as a log.
///
/// @param arguments The command's own arguments, beginning with its name.
/// @param out Help, the listing, a tool and the result's path.
/// @param err Progress, notices and errors.
/// @param start Starts the Qt application once the arguments are good.
/// @return ::arraw::cli::Success; ::arraw::cli::Failed when the run failed or was cancelled,
/// preflight included; ::arraw::cli::UsageError for wrong arguments: an unknown tool or one whose
/// programs are missing, a mode it does not accept, too few inputs, an input given twice, a
/// reference that is not an input.
[[nodiscard]] int runToolCommand(const QStringList& arguments, std::ostream& out, std::ostream& err,
                                 const StartApplication& start);

} // namespace arraw::cli
