"""Write the seed corpus of the four fuzz targets below fuzz/corpus.

    python3 fuzz/make_corpus.py [--corpus-directory DIRECTORY]

The seeds come from tools/msgpack_reference.py, the second implementation of MessagePack that shares no code with
msgpack-c, so a seed is not a byte string that the C++ code produced and then trusts:

    message_reader, message_inspector  the small golden files of tests/test_data/format and the hostile inputs of L041
                                       (allocation, depth and node bombs, bad UTF-8, trailing bytes, NaN, enum range)
    envelope                           the released envelopes of tests/test_data/protocol and damaged copies of them
    message_stream_reader              journal records [sequence, wall time, record type, payload, CRC32]: intact, torn,
                                       corrupt, with garbage between them, with a bomb as a record

The first byte of every seed of message_stream_reader selects the chunks of fuzz/fuzz_MessageStreamReader.cpp: the
byte modulo 64, plus one, is the largest chunk size, and the byte seeds the random sizes up to it. The rest is the
stream. The other targets take the seed as the message.
A file is rewritten only when its bytes change. Run it again whenever a layout changes: a stale seed only reaches the
first check of its target. Every seed is at most 4097 bytes; without -max_len libFuzzer takes the larger of 4096 bytes
and the largest file of a corpus as its input size.
"""

import argparse
import os
import sys

# directory of the reference tool
TOOLS_DIRECTORY = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'tools')

# targets of the fuzz sources, one corpus directory each, named as fuzz/run_fuzzers.sh names them
TARGETS = ('envelope', 'message_inspector', 'message_reader', 'message_stream_reader')


def main():
    """Write every seed and print the number of seeds of each target."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--corpus-directory', default=os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                                   'corpus'),
                        help='directory of the seed directories (default fuzz/corpus)')
    arguments = parser.parse_args()

    # load the reference tool
    sys.path.insert(0, TOOLS_DIRECTORY)
    import msgpack_reference

    # every target has seeds
    corpus = msgpack_reference.get_corpus()
    missing = [target for target in TARGETS if target not in corpus or not corpus[target]]
    if missing:
        print('no seeds for: %s' % ', '.join(missing), file=sys.stderr)
        return 1

    # write the seeds of each target
    for target in TARGETS:
        seeds = corpus[target]
        if any(len(data) > msgpack_reference.MAXIMUM_SEED_SIZE + 1 for data in seeds.values()):
            print('a seed of %s is above MAXIMUM_SEED_SIZE + 1 bytes' % target, file=sys.stderr)
            return 1
        changed = msgpack_reference.write_files(os.path.join(arguments.corpus_directory, target), seeds)
        print('%s: %d seeds, %d written' % (target, len(seeds), changed))
    return 0


if __name__ == '__main__':
    sys.exit(main())
