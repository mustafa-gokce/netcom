// JavaScript peer of tools/interop/peer_test.py: node peer.mjs CASES_FILE RESULTS_FILE
//
// Reads every case with @msgpack/msgpack and msgpackr, writes every value that the case allows, both under the
// defaults of the library and under the options that a netcom peer needs, and reports the values as tagged JSON.

import { readFileSync, writeFileSync } from 'node:fs';
import * as msgpack from '@msgpack/msgpack';
import { Packr, Unpackr, addExtension } from 'msgpackr';

// range of the integers that both libraries write from a Number as an integer, beyond it as a float 64
const INTEGER_MINIMUM = -(1n << 31n);
const INTEGER_LIMIT = 1n << 32n;

// largest nanoseconds of a timestamp
const NANOSECONDS_MAXIMUM = 999999999;

// extension type of the MessagePack timestamp
const TIMESTAMP_TYPE = -1;

// seconds that fit the 34 bits of the 64 bit timestamp layout
const TIMESTAMP_64_LIMIT = 1n << 34n;

/*
 * Timestamp with the seconds as a BigInt and the nanoseconds, the value that a Date can not hold.
 */
class TimeSpec {
    constructor(seconds, nanoseconds) {
        this.seconds = seconds;
        this.nanoseconds = nanoseconds;
    }
}

/*
 * Extension of a type that no class of the program reads, kept as its type and its bytes.
 */
class OpaqueExtension {
    constructor(type, data) {
        this.type = type;
        this.data = data;
    }
}

/*
 * Get the hex text of bytes.
 */
function getHex(bytes) {
    return Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength).toString('hex');
}

/*
 * Get the bytes of hex text.
 */
function getBytes(hex) {
    return Uint8Array.from(Buffer.from(hex, 'hex'));
}

/*
 * Read a timestamp extension in its 32, 64 or 96 bit layout, the seconds as a BigInt.
 */
function readTimeSpec(data) {
    const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
    let timeSpec = null;
    if (data.byteLength === 4) {
        timeSpec = new TimeSpec(BigInt(view.getUint32(0)), 0);
    } else if (data.byteLength === 8) {
        const high = view.getUint32(0);
        timeSpec = new TimeSpec((BigInt(high & 0x3) << 32n) | BigInt(view.getUint32(4)), high >>> 2);
    } else if (data.byteLength === 12) {
        timeSpec = new TimeSpec(view.getBigInt64(4), view.getUint32(0));
    } else {
        throw new Error('timestamp of ' + data.byteLength + ' bytes');
    }

    // the nanoseconds must stay below a second
    if (timeSpec.nanoseconds > NANOSECONDS_MAXIMUM) {
        throw new Error('timestamp with ' + timeSpec.nanoseconds + ' nanoseconds');
    }
    return timeSpec;
}

/*
 * Write a timestamp extension in its shortest layout.
 */
function writeTimeSpec(timeSpec) {
    if (timeSpec.seconds >= 0n && timeSpec.seconds < TIMESTAMP_64_LIMIT) {
        if (timeSpec.nanoseconds === 0 && timeSpec.seconds < (1n << 32n)) {
            const data = new Uint8Array(4);
            new DataView(data.buffer).setUint32(0, Number(timeSpec.seconds));
            return data;
        }
        const data = new Uint8Array(8);
        const view = new DataView(data.buffer);
        view.setUint32(0, (timeSpec.nanoseconds * 4) + Number(timeSpec.seconds >> 32n));
        view.setUint32(4, Number(timeSpec.seconds & 0xFFFFFFFFn));
        return data;
    }
    const data = new Uint8Array(12);
    const view = new DataView(data.buffer);
    view.setUint32(0, timeSpec.nanoseconds);
    view.setBigInt64(4, timeSpec.seconds);
    return data;
}

/*
 * Get the tagged JSON of a value that a library read.
 */
function getTagged(value) {
    if (value === null || value === undefined) {
        return ['nil'];
    }
    if (typeof value === 'boolean') {
        return ['bool', value];
    }
    if (typeof value === 'bigint') {
        return ['int', value.toString()];
    }
    if (typeof value === 'number') {
        if (Number.isSafeInteger(value) && !Object.is(value, -0)) {
            return ['int', String(value)];
        }
        const data = new Uint8Array(8);
        new DataView(data.buffer).setFloat64(0, value);
        return ['float', getHex(data)];
    }
    if (typeof value === 'string') {
        return ['str', Buffer.from(value, 'utf8').toString('hex')];
    }
    if (value instanceof Uint8Array) {
        return ['bin', getHex(value)];
    }
    if (value instanceof Date) {
        if (Number.isNaN(value.getTime())) {
            throw new Error('invalid Date');
        }
        const milliseconds = BigInt(value.getTime());
        const seconds = milliseconds >= 0n ? milliseconds / 1000n : -((999n - milliseconds) / 1000n);
        return ['timestamp', seconds.toString(), Number(milliseconds - seconds * 1000n) * 1000000];
    }
    if (value instanceof TimeSpec) {
        return ['timestamp', value.seconds.toString(), value.nanoseconds];
    }
    if (value instanceof msgpack.ExtData || value instanceof OpaqueExtension) {
        return ['ext', value.type, getHex(value.data)];
    }
    if (Array.isArray(value)) {
        return ['array', value.map(getTagged)];
    }
    if (value instanceof Map) {
        return ['map', Array.from(value, (pair) => [getTagged(pair[0]), getTagged(pair[1])])];
    }
    return ['map', Object.entries(value).map((pair) => [getTagged(pair[0]), getTagged(pair[1])])];
}

/*
 * Get the value that a JavaScript program builds for tagged JSON: Number, Date and Object as a program writes them,
 * or with fixed true BigInt beyond 32 bits, TimeSpec and Map.
 */
function getValue(tagged, fixed, extension) {
    switch (tagged[0]) {
    case 'nil':
        return null;
    case 'bool':
        return tagged[1];
    case 'int': {
        const number = BigInt(tagged[1]);
        const small = number >= INTEGER_MINIMUM && number < INTEGER_LIMIT;
        return fixed && !small ? number : Number(number);
    }
    case 'float':
        return new DataView(getBytes(tagged[1]).buffer).getFloat64(0);
    case 'str':
        return Buffer.from(tagged[1], 'hex').toString('utf8');
    case 'bin':
        return getBytes(tagged[1]);
    case 'timestamp': {
        if (fixed) {
            return new TimeSpec(BigInt(tagged[1]), tagged[2]);
        }
        return new Date(Number(tagged[1]) * 1000 + Math.floor(tagged[2] / 1000000));
    }
    case 'ext':
        return extension(tagged[1], getBytes(tagged[2]));
    case 'array':
        return tagged[1].map((element) => getValue(element, fixed, extension));
    default: {
        const pairs = tagged[1].map((pair) => [getValue(pair[0], fixed, extension),
                                               getValue(pair[1], fixed, extension)]);
        if (fixed && tagged[1].some((pair) => pair[0][0] !== 'str')) {
            return new Map(pairs);
        }
        return Object.fromEntries(pairs);
    }
    }
}

/*
 * Get the installed version of a package, which does not export its package.json.
 */
function getVersion(name) {
    const path = new URL('node_modules/' + name + '/package.json', import.meta.url);
    return JSON.parse(readFileSync(path, 'utf8')).version;
}

/*
 * Get the tagged JSON of a read or its error.
 */
function getRead(read, data) {
    try {
        return getTagged(read(data));
    } catch (error) {
        return { error: String(error.message || error) };
    }
}

/*
 * Get the hex of a write or its error.
 */
function getWritten(write, value) {
    try {
        return getHex(write(value));
    } catch (error) {
        return { error: String(error.message || error) };
    }
}

// @msgpack/msgpack: the timestamp as a TimeSpec with BigInt seconds, the other types untouched
const timeSpecCodec = new msgpack.ExtensionCodec();
timeSpecCodec.register({
    type: TIMESTAMP_TYPE,
    encode: (value) => (value instanceof TimeSpec ? writeTimeSpec(value) : null),
    decode: (data) => readTimeSpec(data),
});

// msgpackr: the unsigned type bytes that msgpackr itself leaves free, before any extension is added
const freeTypes = [];
const builtinUnpackr = new Unpackr({ useRecords: false });
for (let typeByte = 0; typeByte < 0xFF; typeByte++) {
    try {
        builtinUnpackr.unpack(Uint8Array.from([0xD4, typeByte, 0]));
    } catch (error) {
        if (/Unknown extension/.test(String(error.message))) {
            freeTypes.push(typeByte);
        }
    }
}

// msgpackr: one opaque class per free type from 1 to 127, msgpackr can not write the type 0
const opaqueClasses = new Map();

/*
 * Get an extension for msgpackr: an instance of the opaque class of its type, or the ExtData that it can not write.
 */
function getOpaqueExtension(type, data) {
    const opaqueClass = opaqueClasses.get(type);
    return opaqueClass ? new opaqueClass(type, data) : new msgpack.ExtData(type, data);
}

/*
 * Add the extensions of a netcom peer to msgpackr, whose table of extensions serves every Packr and Unpackr: the
 * timestamp as a TimeSpec and an opaque reader for every free type, a writer for the free types from 1 to 127.
 */
function addNetcomExtensions() {
    addExtension({ Class: TimeSpec, type: 0xFF, pack: writeTimeSpec, unpack: readTimeSpec });
    freeTypes.forEach((typeByte) => {
        const type = typeByte < 0x80 ? typeByte : typeByte - 0x100;
        if (type < 1) {
            addExtension({ type: typeByte, unpack: (data) => new OpaqueExtension(type, Uint8Array.from(data)) });
            return;
        }
        const opaqueClass = class extends OpaqueExtension {};
        opaqueClasses.set(type, opaqueClass);
        addExtension({
            Class: opaqueClass,
            type,
            pack: (value) => value.data,
            unpack: (data) => new opaqueClass(type, Uint8Array.from(data)),
        });
    });
}

// the configurations: the defaults of each library and the options that a netcom peer needs
const msgpackrPackr = new Packr({ useRecords: false });
const msgpackrUnpackr = new Unpackr({ useRecords: false });
const fixedPackr = new Packr({ useRecords: false, variableMapSize: true });
const fixedUnpackr = new Unpackr({ useRecords: false, mapsAsObjects: false, int64AsType: 'bigint' });
const configurations = [
    {
        name: '@msgpack/msgpack',
        read: (data) => msgpack.decode(data),
        write: (value) => msgpack.encode(value),
        fixed: false,
        extension: (type, data) => new msgpack.ExtData(type, data),
    },
    {
        name: '@msgpack/msgpack fixed',
        read: (data) => msgpack.decode(data, { useBigInt64: true, extensionCodec: timeSpecCodec }),
        write: (value) => msgpack.encode(value, { useBigInt64: true, extensionCodec: timeSpecCodec }),
        fixed: true,
        extension: (type, data) => new msgpack.ExtData(type, data),
    },
    {
        name: 'msgpackr',
        read: (data) => msgpackrUnpackr.unpack(data),
        write: (value) => msgpackrPackr.pack(value),
        fixed: false,
        extension: (type, data) => new msgpack.ExtData(type, data),
    },
    {
        name: 'msgpackr fixed',
        read: (data) => fixedUnpackr.unpack(data),
        write: (value) => fixedPackr.pack(value),
        fixed: true,
        extension: getOpaqueExtension,
        setup: addNetcomExtensions,
    },
];

/*
 * Run every case under every configuration and write the results.
 */
function main() {
    if (process.argv.length !== 4) {
        console.error('usage: node peer.mjs CASES_FILE RESULTS_FILE');
        process.exit(64);
    }
    const cases = JSON.parse(readFileSync(process.argv[2], 'utf8'));
    const results = {
        versions: {
            '@msgpack/msgpack': getVersion('@msgpack/msgpack'),
            msgpackr: getVersion('msgpackr'),
            node: process.versions.node,
        },
        configurations: {},
        shapes: {},
    };

    // the msgpackr records, before the opaque classes take the free extension types
    const records = new Packr({ useRecords: true }).pack([{ sensor: 1, value: 2.5 }, { sensor: 2, value: 3.5 }]);
    results.shapes['msgpackr records'] = { written: getHex(records) };
    results.shapes['msgpackr records off'] = {
        written: getHex(msgpackrPackr.pack([{ sensor: 1, value: 2.5 }, { sensor: 2, value: 3.5 }])),
    };
    // every case under every configuration
    configurations.forEach((configuration) => {
        if (configuration.setup) {
            configuration.setup();
        }
        const outcome = {};
        cases.forEach((entry) => {
            const result = { read: getRead(configuration.read, getBytes(entry.hex)) };
            if (entry.write) {
                const value = getValue(entry.value, configuration.fixed, configuration.extension);
                result.written = getWritten(configuration.write, value);
            }
            outcome[entry.name] = result;
        });
        results.configurations[configuration.name] = outcome;
    });
    writeFileSync(process.argv[3], JSON.stringify(results));
}

main();
