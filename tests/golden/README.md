# Golden profiler files

These fixtures cover v1.2, v1.3, v2.0 and the current v2.1 wire format.
The basic v1.3, v2.0 and v2.1 examples each contain one descriptor, one
thread and one block. Tests decode the hex text to the original binary
bytes before parsing.

Changing a fixture requires an intentional format-compatibility decision. A
normal product patch release must not rewrite the v2.1 fixture.

`v1_2_sh.prof.hex` and `v1_2_worker.prof.hex` come from v1.2.0 with the
system thread ID lookup adapted for Darwin. Both include a context switch
to thread 7, stored as a 32-bit ID immediately before the process name.
The short name makes the record smaller than a modern context switch.
The longer name also checks that the reader uses the correct name offset.

`v2_1_writer.prof.hex` is different in kind: it was produced by building
easy_profiler v2.1.0 and running its writer (the path behind the GUI's
"Save As"), not by the current code. It pins the historic spelling of
`descriptors_memory_size`, which counted the two-byte record prefixes.
Regenerating it with a current build defeats its purpose and the test
that uses it will say so.

`v2_1_writer_resaved.prof.hex` comes from the same writer code (reader.cpp
and writer.cpp at `7ef14b9` are byte-identical to the v2.1.0 tag) and pins
the compounding effect of that spelling: a dump with 17 descriptors and one
block was loaded and saved six times in a row, so its header declares
`payloadSum + 12 * descriptors_count` for a descriptor section that holds
only the payload. The reader must open it like the first save.

`v2_1_long_string.prof.hex` is a dump from v2.1.0. Its `EASY_STRING` call
recorded 2822 bytes of `x` without a terminator. This exceeds the current
capture limit but fits in the original value record.
