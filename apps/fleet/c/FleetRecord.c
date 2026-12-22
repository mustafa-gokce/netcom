#include "FleetRecord.h"

#include <math.h>
#include <string.h>

#include <msgpack.h>

/*
 * Field count of a sample and of an envelope.
 */
#define FLEET_RECORD_SAMPLE_FIELD_COUNT 4
#define FLEET_RECORD_ENVELOPE_FIELD_COUNT 5

/*
 * Sensor kinds of the fleet in the order of their numbers, the table of FleetDefinitions in C.
 */
static const struct FleetSensor fleetSensors[] = {
    {1, "temp", FLEET_NUMBER_INT16, 100.0},
    {2, "hum", FLEET_NUMBER_INT16, 100.0},
    {3, "pres", FLEET_NUMBER_FLOAT32, 1.0},
    {4, "volt", FLEET_NUMBER_INT16, 1000.0},
    {5, "energy", FLEET_NUMBER_FLOAT64, 1.0},
    {6, "vib", FLEET_NUMBER_FLOAT32, 1.0},
    {7, "batt", FLEET_NUMBER_INT16, 10.0},
    {8, "rssi", FLEET_NUMBER_INT16, 1.0},
};

/*
 * Write callback of the packer: copy the bytes into the fixed buffer or mark it as overflowed.
 */
static int fleetWriteBytes(void *data, const char *bytes, size_t size);

/*
 * Scale and round the value of an integer sensor like the C++ fleet, -1 when it is not finite or out of its range.
 */
static int fleetGetScaledValue(const struct FleetSensor *sensor, double value, int64_t *scaledValue);

const struct FleetSensor *fleetGetSensor(const uint8_t sensorKind)
{
    // kinds are numbered from 1 in table order
    const size_t sensorCount = sizeof(fleetSensors) / sizeof(fleetSensors[0]);
    if (sensorKind == 0 || sensorKind > sensorCount) {
        return NULL;
    }
    return &fleetSensors[sensorKind - 1];
}

void fleetInitBuffer(struct FleetBuffer *buffer, uint8_t *data, const size_t capacity)
{
    // the storage belongs to the owner
    buffer->data = data;
    buffer->capacity = capacity;
    fleetClearBuffer(buffer);
}

void fleetClearBuffer(struct FleetBuffer *buffer)
{
    // nothing written yet
    buffer->size = 0;
    buffer->overflowed = 0;
}

int fleetWriteSample(struct FleetBuffer *buffer,
                     const uint8_t sensorKind,
                     const int64_t sampleTime,
                     const double value,
                     const uint8_t qualityFlags)
{
    // sensor must be known, a value must be finite and an integer value must fit its type
    const struct FleetSensor *sensor = fleetGetSensor(sensorKind);
    if (sensor == NULL || !isfinite(value)) {
        return -1;
    }
    const int scaled = sensor->numberType == FLEET_NUMBER_INT16
                       || sensor->numberType == FLEET_NUMBER_INT32;
    int64_t scaledValue = 0;
    if (scaled && fleetGetScaledValue(sensor, value, &scaledValue) != 0) {
        return -1;
    }

    // split the time into whole seconds and nanoseconds that are never negative
    const int64_t millisecondsPerSecond = 1000;
    const int64_t nanosecondsPerMillisecond = 1000000;
    msgpack_timestamp timestamp;
    int64_t restMilliseconds = sampleTime % millisecondsPerSecond;
    timestamp.tv_sec = sampleTime / millisecondsPerSecond;
    if (restMilliseconds < 0) {
        restMilliseconds += millisecondsPerSecond;
        --timestamp.tv_sec;
    }
    timestamp.tv_nsec = (uint32_t) (restMilliseconds * nanosecondsPerMillisecond);

    // write the fields in wire order, the packer picks the smallest form of every number
    msgpack_packer packer;
    msgpack_packer_init(&packer, buffer, fleetWriteBytes);
    int result = msgpack_pack_array(&packer, FLEET_RECORD_SAMPLE_FIELD_COUNT);
    result |= msgpack_pack_uint64(&packer, sensor->sensorKind);
    result |= msgpack_pack_timestamp(&packer, &timestamp);
    if (scaled) {
        result |= msgpack_pack_int64(&packer, scaledValue);
    } else {
        result |= msgpack_pack_double(&packer, value);
    }
    result |= msgpack_pack_uint64(&packer, qualityFlags);
    return result == 0 ? 0 : -1;
}

int fleetWriteEnvelope(struct FleetBuffer *buffer,
                       const uint16_t messageType,
                       const uint64_t requestId,
                       const int64_t sentTime,
                       const uint8_t *body,
                       const size_t bodySize)
{
    // write the fields in wire order, the body is a bin of its own MessagePack bytes
    msgpack_packer packer;
    msgpack_packer_init(&packer, buffer, fleetWriteBytes);
    int result = msgpack_pack_array(&packer, FLEET_RECORD_ENVELOPE_FIELD_COUNT);
    result |= msgpack_pack_uint64(&packer, FLEET_RECORD_PROTOCOL_VERSION);
    result |= msgpack_pack_uint64(&packer, messageType);
    result |= msgpack_pack_uint64(&packer, requestId);
    result |= msgpack_pack_int64(&packer, sentTime);
    result |= msgpack_pack_bin(&packer, bodySize);
    result |= msgpack_pack_bin_body(&packer, body, bodySize);
    return result == 0 ? 0 : -1;
}

static int fleetWriteBytes(void *data, const char *bytes, const size_t size)
{
    // a write that does not fit spoils the whole message
    struct FleetBuffer *buffer = (struct FleetBuffer *) data;
    if (buffer->overflowed || size > buffer->capacity - buffer->size) {
        buffer->overflowed = 1;
        return -1;
    }
    if (size > 0) {
        memcpy(buffer->data + buffer->size, bytes, size);
        buffer->size += size;
    }
    return 0;
}

static int fleetGetScaledValue(const struct FleetSensor *sensor,
                               const double value,
                               int64_t *scaledValue)
{
    // value must be finite
    const double scaled = round(value * sensor->scale);
    if (!isfinite(scaled)) {
        return -1;
    }

    // scaled value must fit the integer type
    const double minimumValue = sensor->numberType == FLEET_NUMBER_INT16 ? (double) INT16_MIN
                                                                         : (double) INT32_MIN;
    const double maximumValue = sensor->numberType == FLEET_NUMBER_INT16 ? (double) INT16_MAX
                                                                         : (double) INT32_MAX;
    if (scaled < minimumValue || scaled > maximumValue) {
        return -1;
    }
    *scaledValue = (int64_t) scaled;
    return 0;
}
