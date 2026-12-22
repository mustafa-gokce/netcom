#include "../dep/msgpack-c/fuzz/unpack_pack_fuzzer.cpp"

/*
 * NOTE: the include above is the fuzz entry point of msgpack-c itself, its OSS-Fuzz target, unchanged.
 * The harness unpacks with limits of 1000 and packs the object again, it catches every exception of msgpack-c.
 * Only a crash, a leak or undefined behaviour is a finding.
 * Its seed corpus and its two regression inputs are copied to fuzz/corpus/msgpack_upstream by fuzz/make_corpus.py.
 */
