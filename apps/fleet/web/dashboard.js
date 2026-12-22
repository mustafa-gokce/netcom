// dashboard.js
//
// The browser side of the fleet dashboard without npm: a ZWS 2.0 client on the WebSocket of the browser and a
// MessagePack decoder for the bodies of the fleet. netcom_fleet_web relays the public topics of the proxy.
//
// ZWS 2.0 (RFC 45) carries one ZeroMQ frame in one binary WebSocket message whose first byte is a flag: 0x00 the last
// frame, 0x01 more frames follow, 0x02 a command. The page offers the bare subprotocol "ZWS2.0": both peers send one
// routing-id frame and run no mechanism. libzmq's ws encoder has no SUBSCRIBE command, so a subscription is a message
// whose body starts with the byte 0x01, followed by the prefix.
//
// A publication is two frames, the topic and the envelope [version, type, sequence, sent time, body]. A SAMPLE body is
// [sensor kind, time as the timestamp extension -1, value, quality flags]; an integer value is scaled by its kind.

'use strict';

// flag bytes of ZWS 2.0 and the first byte of a subscription
const ZWS_LAST = 0x00;
const ZWS_MORE = 0x01;
const ZWS_COMMAND = 0x02;
const SUBSCRIBE = 0x01;

// message type of a SAMPLE envelope, the version of the envelope
const SAMPLE_TYPE = 0x0301;
const ENVELOPE_VERSION = 1;

// limits of the decoder, so a hostile body can not make the page allocate without end
const MAXIMUM_DEPTH = 8;
const MAXIMUM_LENGTH = 4096;

// longest wait between two connection attempts
const MAXIMUM_RETRY_MSEC = 8000;

// sensor kinds of FleetDefinitions: topic name, unit and the scale of an integer value
const SENSOR_KINDS = {
    1: { name: 'temp', unit: 'degC', scale: 100 },
    2: { name: 'hum', unit: '%', scale: 100 },
    3: { name: 'pres', unit: 'hPa', scale: 1 },
    4: { name: 'volt', unit: 'V', scale: 1000 },
    5: { name: 'energy', unit: 'kWh', scale: 1 },
    6: { name: 'vib', unit: 'mm/s', scale: 1 },
    7: { name: 'batt', unit: '%', scale: 10 },
    8: { name: 'rssi', unit: 'dBm', scale: 1 },
};

// a timestamp of the extension type -1, seconds and nanoseconds since 1970
class Timestamp {
    constructor(seconds, nanoseconds) {
        this.seconds = seconds;
        this.nanoseconds = nanoseconds;
    }

    // milliseconds since 1970 as a number
    getMilliseconds() {
        return Number(this.seconds) * 1000 + Math.floor(this.nanoseconds / 1000000);
    }
}

// decode one MessagePack object from the bytes, throw an Error for a truncated or unknown encoding
function decodeMessagePack(bytes) {
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    let offset = 0;

    // take a number of bytes, refuse to read past the end
    function take(size) {
        if (size > bytes.length - offset) {
            throw new Error('truncated at ' + offset);
        }
        const start = offset;
        offset += size;
        return start;
    }

    // read an integer of 64 bits, a BigInt keeps every value exact
    function readUint64() {
        return view.getBigUint64(take(8));
    }
    function readInt64() {
        return view.getBigInt64(take(8));
    }

    // read a length and check it against the limit
    function readLength(size) {
        const length = size === 1 ? view.getUint8(take(1)) : size === 2 ? view.getUint16(take(2)) : view.getUint32(take(4));
        if (length > MAXIMUM_LENGTH) {
            throw new Error('length ' + length + ' above the limit');
        }
        return length;
    }

    // read the extension of a type and a length, the type -1 is the timestamp
    function readExtension(length) {
        const type = view.getInt8(take(1));
        const start = take(length);
        if (type !== -1) {
            return { type: type, data: bytes.slice(start, start + length) };
        }
        if (length === 4) {
            return new Timestamp(BigInt(view.getUint32(start)), 0);
        }
        if (length === 8) {
            const high = view.getUint32(start);
            const low = view.getUint32(start + 4);
            return new Timestamp((BigInt(high & 0x3) << 32n) | BigInt(low), high >>> 2);
        }
        if (length === 12) {
            return new Timestamp(view.getBigInt64(start + 4), view.getUint32(start));
        }
        throw new Error('timestamp of ' + length + ' bytes');
    }

    // read an object of any type, containers one level deeper
    function readObject(depth) {
        if (depth > MAXIMUM_DEPTH) {
            throw new Error('nesting above the limit');
        }
        const marker = view.getUint8(take(1));
        if (marker <= 0x7f) return marker;
        if (marker >= 0xe0) return marker - 0x100;
        if ((marker & 0xf0) === 0x80) return readMap(marker & 0x0f, depth);
        if ((marker & 0xf0) === 0x90) return readArray(marker & 0x0f, depth);
        if ((marker & 0xe0) === 0xa0) return readString(marker & 0x1f);
        switch (marker) {
        case 0xc0: return null;
        case 0xc2: return false;
        case 0xc3: return true;
        case 0xc4: return bytes.slice(...span(readLength(1)));
        case 0xc5: return bytes.slice(...span(readLength(2)));
        case 0xc6: return bytes.slice(...span(readLength(4)));
        case 0xc7: return readExtension(readLength(1));
        case 0xc8: return readExtension(readLength(2));
        case 0xc9: return readExtension(readLength(4));
        case 0xca: return view.getFloat32(take(4));
        case 0xcb: return view.getFloat64(take(8));
        case 0xcc: return view.getUint8(take(1));
        case 0xcd: return view.getUint16(take(2));
        case 0xce: return view.getUint32(take(4));
        case 0xcf: return readUint64();
        case 0xd0: return view.getInt8(take(1));
        case 0xd1: return view.getInt16(take(2));
        case 0xd2: return view.getInt32(take(4));
        case 0xd3: return readInt64();
        case 0xd4: return readExtension(1);
        case 0xd5: return readExtension(2);
        case 0xd6: return readExtension(4);
        case 0xd7: return readExtension(8);
        case 0xd8: return readExtension(16);
        case 0xd9: return readString(readLength(1));
        case 0xda: return readString(readLength(2));
        case 0xdb: return readString(readLength(4));
        case 0xdc: return readArray(readLength(2), depth);
        case 0xdd: return readArray(readLength(4), depth);
        case 0xde: return readMap(readLength(2), depth);
        case 0xdf: return readMap(readLength(4), depth);
        default: throw new Error('unknown marker 0x' + marker.toString(16));
        }
    }

    // get the start and the end of the next bytes of a length
    function span(length) {
        const start = take(length);
        return [start, start + length];
    }
    function readString(length) {
        return new TextDecoder('utf-8', { fatal: true }).decode(bytes.subarray(...span(length)));
    }
    function readArray(length, depth) {
        const elements = [];
        for (let index = 0; index < length; ++index) {
            elements.push(readObject(depth + 1));
        }
        return elements;
    }
    function readMap(length, depth) {
        const pairs = new Map();
        for (let index = 0; index < length; ++index) {
            pairs.set(readObject(depth + 1), readObject(depth + 1));
        }
        return pairs;
    }

    // one object, nothing may follow it
    const object = readObject(0);
    if (offset !== bytes.length) {
        throw new Error((bytes.length - offset) + ' bytes after the object');
    }
    return object;
}

// read a publication of two frames into a row, null for a message that is no SAMPLE
function readSample(topicBytes, envelopeBytes) {
    const envelope = decodeMessagePack(envelopeBytes);
    if (!Array.isArray(envelope) || envelope.length < 5 || envelope[0] !== ENVELOPE_VERSION
        || envelope[1] !== SAMPLE_TYPE || !(envelope[4] instanceof Uint8Array)) {
        return null;
    }
    const sample = decodeMessagePack(envelope[4]);
    if (!Array.isArray(sample) || sample.length < 4 || !(sample[1] instanceof Timestamp)) {
        return null;
    }
    const kind = SENSOR_KINDS[sample[0]] || { name: 'kind ' + sample[0], unit: '', scale: 1 };
    const value = typeof sample[2] === 'number' && Number.isInteger(sample[2]) ? sample[2] / kind.scale
        : Number(sample[2]);
    return {
        topic: new TextDecoder().decode(topicBytes),
        sequence: Number(envelope[2]),
        time: sample[1].getMilliseconds(),
        value: value,
        unit: kind.unit,
        flags: sample[3],
    };
}

// the connection to the relay: reconnects with a growing wait, collects frames into messages
class FleetConnection {
    constructor(endpoint, prefix, onMessage, onStatus) {
        this.endpoint = endpoint;
        this.prefix = prefix;
        this.onMessage = onMessage;
        this.onStatus = onStatus;
        this.frames = [];
        this.retryMsec = 500;
        this.connect();
    }

    // open the WebSocket with the bare subprotocol
    connect() {
        this.onStatus('connecting to ' + this.endpoint);
        this.socket = new WebSocket(this.endpoint, ['ZWS2.0']);
        this.socket.binaryType = 'arraybuffer';
        this.socket.onopen = () => this.onOpen();
        this.socket.onmessage = (event) => this.onFrame(new Uint8Array(event.data));
        this.socket.onclose = (event) => this.onClose(event);
    }

    // send the empty routing id, then the subscription, each as one frame
    onOpen() {
        this.retryMsec = 500;
        this.frames = [];
        this.sendFrame(ZWS_LAST, new Uint8Array(0));
        const prefixBytes = new TextEncoder().encode(this.prefix);
        const body = new Uint8Array(1 + prefixBytes.length);
        body[0] = SUBSCRIBE;
        body.set(prefixBytes, 1);
        this.sendFrame(ZWS_LAST, body);
        this.onStatus('subscribed to "' + this.prefix + '" on ' + this.endpoint);
    }

    // send one frame behind its flag byte
    sendFrame(flag, body) {
        const payload = new Uint8Array(1 + body.length);
        payload[0] = flag;
        payload.set(body, 1);
        this.socket.send(payload);
    }

    // collect the frames of a message, a command is skipped
    onFrame(payload) {
        if (payload.length === 0 || (payload[0] & ZWS_COMMAND) !== 0) {
            return;
        }
        this.frames.push(payload.subarray(1));
        if ((payload[0] & ZWS_MORE) === 0) {
            const frames = this.frames;
            this.frames = [];
            this.onMessage(frames);
        }
    }

    // try again after a wait that doubles up to its maximum
    onClose(event) {
        this.onStatus('closed (' + event.code + '), next attempt in ' + this.retryMsec + ' ms');
        setTimeout(() => this.connect(), this.retryMsec);
        this.retryMsec = Math.min(this.retryMsec * 2, MAXIMUM_RETRY_MSEC);
    }
}

// the table of the newest sample of every topic, drawn at most four times a second
function startDashboard() {
    const parameters = new URLSearchParams(window.location.search);
    const endpoint = parameters.get('endpoint') || 'ws://127.0.0.1:5550/fleet';
    const prefix = parameters.get('prefix') || '';
    const rows = new Map();
    const counters = { messages: 0, samples: 0, skipped: 0, gaps: 0 };
    let drawPending = false;

    // keep a message as the newest row of its topic and count a gap of its sequence
    function onMessage(frames) {
        ++counters.messages;
        let row = null;
        try {
            row = frames.length === 2 ? readSample(frames[0], frames[1]) : null;
        } catch (error) {
            row = null;
        }
        if (row === null) {
            ++counters.skipped;
            return;
        }
        ++counters.samples;
        const last = rows.get(row.topic);
        if (last !== undefined && row.sequence > last.sequence + 1) {
            counters.gaps += row.sequence - last.sequence - 1;
        }
        rows.set(row.topic, row);
        if (!drawPending) {
            drawPending = true;
            setTimeout(draw, 250);
        }
    }

    // draw the rows in the order of their topics
    function draw() {
        drawPending = false;
        const body = document.getElementById('rows');
        const topics = Array.from(rows.keys()).sort();
        body.replaceChildren(...topics.map((topic) => {
            const row = rows.get(topic);
            const line = document.createElement('tr');
            [topic, row.value.toFixed(2) + ' ' + row.unit, new Date(row.time).toISOString(), row.sequence,
                '0x' + row.flags.toString(16)].forEach((text) => {
                const cell = document.createElement('td');
                cell.textContent = String(text);
                line.appendChild(cell);
            });
            return line;
        }));
        document.getElementById('counters').textContent = 'topics ' + rows.size + ', messages ' + counters.messages
            + ', samples ' + counters.samples + ', skipped ' + counters.skipped + ', gaps ' + counters.gaps;
    }

    // connect and show the state of the connection
    new FleetConnection(endpoint, prefix, onMessage, (text) => {
        document.getElementById('status').textContent = text;
    });
}

window.addEventListener('load', startDashboard);
