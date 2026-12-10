# SPDX-License-Identifier: Apache-2.0
# Native progress hook after compression of each complete block. The pinned
# source remains untouched; reporting does not alter candidate search or bytes.
string(REPLACE "#include \"image.h\"" "#include \"image.h\"\nextern int etcpack_report_progress;" portable_source "${portable_source}")
set(progress_anchor "\n#if 1\n\t\t\t\tif(verbose)")
string(FIND "${portable_source}" "${progress_anchor}" progress_anchor_offset)
if(progress_anchor_offset EQUAL -1)
  message(FATAL_ERROR "Pinned core progress insertion point was not found")
endif()
set(progress_hook [=[
                if (etcpack_report_progress) {
                    const int progress = static_cast<int>((100LL * countblocks) / totblocks);
                    if (progress > static_cast<int>(oldpercentageblocks)) {
                        printf("[malitc-12]Compression progress: %d %%\n", progress);
                        fflush(stdout);
                    }
                }
]=])
string(REPLACE "${progress_anchor}" "\n${progress_hook}${progress_anchor}" portable_source "${portable_source}")
