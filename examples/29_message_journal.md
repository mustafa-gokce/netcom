# 29 Message Journal

This example appends records with a CRC32 to a binary file, tears the end of the file the way a crash does, continues the file and reads it back with the stream reader that skips the torn tail. Without arguments it runs a self-checking demo in the working directory and removes its file at the end. With `write` and `read` it makes and reads journal files of your own. The program ends with the exit code `0` when every line is as expected, `1` when one is not and `64` for a wrong command line.

## What you will learn

- What one journal record is: an array of sequence, wall time, record type, payload and the CRC32 of the first four fields.
- Why a journal file is the one place of netcom where bytes arrive without frames, and what the CRC32 buys.
- What survives a crash of the process and what a power cut would take: the example flushes every record, the data are in the system, not on the disk.
- How the stream reader reports a torn tail, skips it at the end of the file and finds the records behind it.
- Why a stream of single bytes gives the same records as one big read.

## Before you start

1. Watch lecture L042 "The MessageJournal: append-only records, CRC32, streaming reads, torn tails" (section S010).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_29_message_journal`.

To build only this example, run `cmake --build build --target netcom_example_29_message_journal`.

## Step 1: Read the command line

Open `examples/29_message_journal.cpp`. Find `// command line must be empty, "write FILE COUNT" or "read FILE"`. `parseArguments()` accepts no argument (the demo), `write FILE COUNT` with a positive count and `read FILE`. Everything else prints its reason and the usage on the standard error and ends with the exit code 64.

## Step 2: Read the writing

Find `writeRecords()`. `MessageJournal` opens the file in binary append mode, so on Windows the bytes `0A` and `1A` in a record are not changed. `open()` reads the file and continues the sequence after the last intact record; it fails when the file exists but can not be read, so the numbers of old records are never used again. `getEventRecord()` gives the record type, the wall time and the payload of each number. The wall time is fixed so that the file is the same on every run. Every `append()` builds the record with `getJournalRecordBytes()`, writes it with one call and, because the journal was created with `flushEveryRecord` set, hands it to the system at once.

A flushed record survives the end of the process, for example a `kill -9`. It does not survive a power cut: the system may still hold the bytes in its cache, and netcom never calls `fsync`.

## Step 3: Read the reading

Find `readRecords()`. It feeds the bytes to a `MessageStreamReader` in chunks and takes every record that is ready after each chunk. When the bytes are used up, `getBufferedSize()` is the size of the *torn tail*: an unfinished record that waits for its rest. At the end of a file nothing will come, so `endStream()` lets the reader skip the torn bytes and count them in `getSkippedByteCount()`. The reader also finds the records that follow a torn record, which a plain "wait for more bytes" would hide.

A sequence that does not follow its predecessor is counted as a *gap*: it shows a record that was lost.

## Step 4: Read the demo

Find `runDemo()`. It does five things in turn:

1. It writes 5 records and reads them: 5 records, nothing skipped.
2. It appends the first 7 bytes of the sixth record by hand. This is what a crash in the middle of a write leaves. The reader finds 5 records and a torn tail of 7 bytes.
3. It opens the journal again. The sequence continues at 6, two records follow the torn bytes, and the reader skips exactly the 7 bytes, which form no intact record.
4. It flips one bit in the third record. The CRC32 no longer holds, the reader skips the 27 bytes of the record and goes on at the next record. The sequence shows one gap.
5. It reads the same bytes one byte at a time. The records and the counts are the same.

## Step 5: Run the program

Run `build/netcom_example_29_message_journal`. You get:

```
== write
wrote 5 records
5 records, skipped bytes 0
== torn tail
5 records, torn tail 7 bytes
== continue
next sequence 6
appended 2 records
7 records, skipped bytes 7
the torn bytes stay in the file and are skipped, they form no intact record
== corrupt record
6 records, skipped bytes 34, sequence gaps 1
== 1-byte chunks
6 records, skipped bytes 34, sequence gaps 1
every line was as expected
```

Then run `echo $?` to see the exit code. It prints `0`.

## Step 6: Understand the output

- `5 records, torn tail 7 bytes`: the first 7 bytes of record 6 are in the file, the rest never came.
- `7 records, skipped bytes 7`: records 1 to 5 and the two new ones, 6 and 7. The 7 torn bytes lie between them and are skipped.
- `skipped bytes 34, sequence gaps 1`: 27 bytes of the damaged third record and the 7 torn bytes. Record 3 is missing in the sequence.
- The line with 1-byte chunks repeats the numbers of the line before it: the reader does not depend on the size of the chunks.

## Step 7: Make a journal of your own

Run:

```
build/netcom_example_29_message_journal write build/demo.journal 1000
build/netcom_example_29_message_journal read build/demo.journal
```

The second command prints `1000 records`, `first sequence 1, last sequence 1000` and `skipped bytes 0`. Now cut 7 bytes from the end of the file and read it again:

```
truncate -s -7 build/demo.journal
build/netcom_example_29_message_journal read build/demo.journal
```

It prints `999 records` and `torn tail 24 bytes`: record 1000 has 31 bytes, 24 of them are left.

## Step 8: Ask for the usage

Run `build/netcom_example_29_message_journal --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_29_message_journal [options] [write FILE COUNT | read FILE]
  --help  print this usage text and exit
  write FILE COUNT appends that many records to the file.
  read FILE reads the records of the file and reports a torn tail.
```

An unknown option or argument, such as `build/netcom_example_29_message_journal --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Run `write build/demo.journal 3` on the file that is torn now. The journal continues at sequence 1000, and `read` finds 1002 records and still reports 24 skipped bytes, because the torn bytes stay in the file.
2. Open `build/demo.journal` in a hex viewer (`xxd build/demo.journal | head`) and find the bytes `95 01 CF`: the array of five, the sequence 1 and the wall time. Change one byte of the first record with a hex editor and read the file again.
3. Run `build/netcom_example_29_message_journal write` and `build/netcom_example_29_message_journal read`. Both print the reason `expected no argument, write FILE COUNT or read FILE` and the usage, and the exit code is `64`.
4. In `runDemo()`, change `tornSize` from 7 to 1 and to 26. The demo stays green, only the byte counts change: the reader skips any number of torn bytes. Change it to 27, the size of the whole sixth record. Now the sixth record is complete, the journal continues at 7, and the demo ends with the exit code `1`.

## Where this is used

- `tests/test_MessageJournal.cpp` and `tests/test_MessageStreamReader.cpp`: 1-byte feeds, seeded random splits, torn tail, corrupt record, resynchronisation and the buffer cap.
- `fuzz/fuzz_MessageStreamReader.cpp`: random chunking from the first byte of the input.
- `docs/PROTOCOL.md`, section 7: the layout of the record and the reading rules.
- `tools/interop/interop_test.py`: the same journal files read and written by Python.
- Lectures: L042 (this example), and the studies that keep a log: the ledger saga log, the job queue and the recorder.
