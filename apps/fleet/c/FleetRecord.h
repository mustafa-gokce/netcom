#ifndef NETCOM_FLEET_RECORD_H
#define NETCOM_FLEET_RECORD_H

#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus)
extern "C" {
#endif

/*
 * Message type of a sample in its envelope, FleetMessageType::SAMPLE of the C++ fleet.
 */
#define FLEET_RECORD_SAMPLE_MESSAGE_TYPE 0x0301

/*
 * Protocol version of the netcom envelope.
 */
#define FLEET_RECORD_PROTOCOL_VERSION 1

/*
 * Number type of a sensor: a scaled 16-bit or 32-bit integer or a float on the wire.
 */
enum FleetNumberType {
    FLEET_NUMBER_UNKNOWN = 0, // unknown number type
    FLEET_NUMBER_FLOAT32 = 1, // written as a float 64 like every float of a sample
    FLEET_NUMBER_FLOAT64 = 2, // written as a float 64
    FLEET_NUMBER_INT16 = 3,   // value times the scale as a 16-bit integer
    FLEET_NUMBER_INT32 = 4,   // value times the scale as a 32-bit integer
};

/*
 * Sensor kind of the fleet: its number, its topic level, its number type and its scale.
 */
struct FleetSensor
{
    uint8_t sensorKind;              // number of the sensor kind on the wire
    const char *name;                // topic level of the sensor
    enum FleetNumberType numberType; // encoding of the value
    double scale;                    // factor of a scaled integer
};

/*
 * Buffer of fixed size that the packer writes into, the device owns its storage and nothing is allocated.
 * A write that does not fit marks the buffer as overflowed and its bytes are no message.
 */
struct FleetBuffer
{
    uint8_t *data;   // storage of the owner
    size_t capacity; // bytes of the storage
    size_t size;     // bytes written
    int overflowed;  // nonzero after a write that did not fit
};

/*
 * Get the sensor of a sensor kind, NULL for an unknown kind.
 */
const struct FleetSensor *fleetGetSensor(uint8_t sensorKind);

/*
 * Point a buffer at the storage of the owner and empty it.
 */
void fleetInitBuffer(struct FleetBuffer *buffer, uint8_t *data, size_t capacity);

/*
 * Empty a buffer for the next message, the storage stays.
 */
void fleetClearBuffer(struct FleetBuffer *buffer);

/*
 * Write the body of a sample: the array [sensor kind, sample time as the timestamp extension, value, quality flags].
 * The sample time is the wall time in milliseconds since 1970.
 * The value of an integer sensor is scaled and rounded, the one of a float sensor is a float 64.
 * Get 0 for success, -1 for an unknown sensor, a value that is not finite or out of its range or a full buffer.
 */
int fleetWriteSample(struct FleetBuffer *buffer,
                     uint8_t sensorKind,
                     int64_t sampleTime,
                     double value,
                     uint8_t qualityFlags);

/*
 * Write an envelope: the array [version, message type, request id, sent time, body as bin].
 * The sent time is the wall time in milliseconds since 1970.
 * Get 0 for success, -1 for a full buffer.
 */
int fleetWriteEnvelope(struct FleetBuffer *buffer,
                       uint16_t messageType,
                       uint64_t requestId,
                       int64_t sentTime,
                       const uint8_t *body,
                       size_t bodySize);

#if defined(__cplusplus)
}
#endif

#endif // NETCOM_FLEET_RECORD_H
