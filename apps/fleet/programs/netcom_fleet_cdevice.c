#include <errno.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include <zmq.h>

#include "../c/FleetRecord.h"

/*
 * Settings of the device, the ones of FleetSettings and FleetDefinitions for the fleet in C.
 */
#define CDEVICE_PROGRAM_NAME "netcom_fleet_cdevice"
#define CDEVICE_DEFAULT_NAME "site9.dev0001"
#define CDEVICE_DEFAULT_LIVE "tcp://127.0.0.1:5561"
#define CDEVICE_PROXY_KEY_NAME "fleet-proxy"
#define CDEVICE_SENSOR_COUNT 4
#define CDEVICE_MAXIMUM_RATE 1000
#define CDEVICE_MAXIMUM_NAME_SIZE 64
#define CDEVICE_MAXIMUM_TOPIC_SIZE 80
#define CDEVICE_MAXIMUM_PATH_SIZE 1024
#define CDEVICE_KEY_SIZE 40
#define CDEVICE_BODY_CAPACITY 64
#define CDEVICE_ENVELOPE_CAPACITY 128
#define CDEVICE_SEND_HIGH_WATER_MARK 1000
#define CDEVICE_EXIT_MISUSE 64
#define CDEVICE_MICROSECONDS_PER_SECOND 1000000
#define CDEVICE_MICROSECONDS_PER_MILLISECOND 1000

/*
 * Command line of the device, filled once at the start.
 */
static const char *deviceName = CDEVICE_DEFAULT_NAME;   // name site<N>.dev<NNNN>, the topic prefix
static const char *liveEndpoint = CDEVICE_DEFAULT_LIVE; // ingest XSUB of the proxy
static const char *keyDirectory = "";                   // key files for CURVE, empty for none
static unsigned long sampleRate = 1;                    // samples per second of every sensor
static unsigned long sampleCount = 0;                   // samples of every sensor, 0 until a stop

/*
 * State of the running device: fixed buffers, topics and counters, no allocation after the start.
 */
static uint8_t bodyStorage[CDEVICE_BODY_CAPACITY];         // storage of the sample body
static uint8_t envelopeStorage[CDEVICE_ENVELOPE_CAPACITY]; // storage of the envelope
static struct FleetBuffer bodyBuffer;     // writer of the sample body on its storage
static struct FleetBuffer envelopeBuffer; // writer of the envelope on its storage
static char topics[CDEVICE_SENSOR_COUNT][CDEVICE_MAXIMUM_TOPIC_SIZE]; // topic of every sensor
static uint64_t topicSequences[CDEVICE_SENSOR_COUNT]; // sequence of every topic from 1
static unsigned long sentCount = 0;                   // samples that went out
static unsigned long refusedCount = 0;                // samples that could not be packed or sent
static volatile sig_atomic_t stopped = 0;             // Ctrl-C asked for the end

/*
 * Print the usage text on a stream.
 */
static void printUsage(FILE *stream);

/*
 * Parse the command line into the settings, exit code -1 to run, otherwise the code to exit with.
 */
static int parseCommandLine(int argc, const char *const argv[]);

/*
 * Parse an unsigned number from 0 to a maximum, 0 for success and -1 for a wrong text.
 */
static int parseNumber(const char *text, unsigned long maximum, unsigned long *number);

/*
 * Check that a name is site followed by one to three digits, a dot, dev and four digits.
 */
static int getDeviceNameValid(const char *name);

/*
 * Read the first lines of a key file into keys of 40 characters, 0 for success and -1 for a missing or short file.
 */
static int readKeyLines(const char *path, char keys[][CDEVICE_KEY_SIZE + 1], int lineCount);

/*
 * Set the CURVE options of the PUB from the key files of the device and the proxy, 0 for success.
 */
static int setCurveOptions(void *socket);

/*
 * Overwrite memory that held a secret key with zeros.
 */
static void wipeMemory(void *data, size_t size);

/*
 * Get the wall time in milliseconds since 1970.
 */
static int64_t getWallTime(void);

/*
 * Get the value of a sensor at a sample index, a slow wave around a level that fits the sensor.
 */
static double getSensorValue(int sensorIndex, unsigned long sampleIndex);

/*
 * Pack one sample with its envelope and publish it under its topic without waiting.
 */
static void publishSample(void *socket, int sensorIndex, unsigned long sampleIndex);

/*
 * Listen for Ctrl-C and ask the loop to stop.
 */
static void onStopSignal(int signalNumber);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    // command line must be valid, C turns char ** into a read-only view only with a cast
    const int parseResult = parseCommandLine(argc, (const char *const *) argv);
    if (parseResult >= 0) {
        return parseResult;
    }

    // a secured device needs a libzmq with CURVE
    if (keyDirectory[0] != '\0' && !zmq_has("curve")) {
        (void) fprintf(stderr, "this libzmq has no CURVE, --keys can not be used\n");
        return 1;
    }

    // topic of every sensor: the device name and the sensor name
    for (int sensorIndex = 0; sensorIndex < CDEVICE_SENSOR_COUNT; ++sensorIndex) {
        const struct FleetSensor *sensor = fleetGetSensor((uint8_t) (sensorIndex + 1));
        (void) snprintf(topics[sensorIndex],
                        sizeof(topics[sensorIndex]),
                        "%s.%s",
                        deviceName,
                        sensor->name);
    }

    // the two writers keep their storage for the whole run, every sample clears them
    fleetInitBuffer(&bodyBuffer, bodyStorage, sizeof(bodyStorage));
    fleetInitBuffer(&envelopeBuffer, envelopeStorage, sizeof(envelopeStorage));

    // the live PUB connects to the ingest XSUB of the proxy, as a CURVE client when keys are given
    void *context = zmq_ctx_new();
    void *socket = zmq_socket(context, ZMQ_PUB);
    const int linger = 0;
    const int sendHighWaterMark = CDEVICE_SEND_HIGH_WATER_MARK;
    int opened = socket != NULL && zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger)) == 0
                 && zmq_setsockopt(socket, ZMQ_SNDHWM, &sendHighWaterMark, sizeof(sendHighWaterMark))
                        == 0;
    if (!opened) {
        (void) fprintf(stderr,
                       "device %s can not open its PUB: %s\n",
                       deviceName,
                       zmq_strerror(zmq_errno()));
    } else if (keyDirectory[0] != '\0' && setCurveOptions(socket) != 0) {
        opened = 0;
    } else if (zmq_connect(socket, liveEndpoint) != 0) {
        (void) fprintf(stderr,
                       "device %s can not connect to %s: %s\n",
                       deviceName,
                       liveEndpoint,
                       zmq_strerror(zmq_errno()));
        opened = 0;
    }
    if (!opened) {
        if (socket != NULL) {
            zmq_close(socket);
        }
        zmq_ctx_term(context);
        return 1;
    }
    (void) printf("Started FleetCDevice on %s\n", liveEndpoint);
    (void) fflush(stdout);

    // one round of every sensor per period until the count or a stop
    (void) signal(SIGINT, onStopSignal);
    (void) signal(SIGTERM, onStopSignal);
    const unsigned long samplePeriod = CDEVICE_MICROSECONDS_PER_SECOND / sampleRate;
    void *stopwatch = zmq_stopwatch_start();
    unsigned long nextTime = 0;
    for (unsigned long sampleIndex = 0; !stopped && (sampleCount == 0 || sampleIndex < sampleCount);
         ++sampleIndex) {
        for (int sensorIndex = 0; sensorIndex < CDEVICE_SENSOR_COUNT; ++sensorIndex) {
            publishSample(socket, sensorIndex, sampleIndex);
        }

        /*
         * The stopwatch of libzmq is steady, a step of the wall clock does not change the pace.
         * Its microseconds wrap after 71 minutes where unsigned long has 32 bits, the signed difference stays right.
         * zmq_poll without items sleeps on every platform, a signal ends the wait early on Linux.
         * On Windows the loop sees the signal after the wait.
         */
        nextTime += samplePeriod;
        const long waitTime = (long) (nextTime - zmq_stopwatch_intermediate(stopwatch));
        if (waitTime > 0) {
            zmq_poll(NULL,
                     0,
                     (waitTime + CDEVICE_MICROSECONDS_PER_MILLISECOND - 1)
                         / CDEVICE_MICROSECONDS_PER_MILLISECOND);
        }
    }
    (void) zmq_stopwatch_stop(stopwatch);

    // the summary line that scripts parse
    (void) printf("summary device=%s sent=%lu refused=%lu\n", deviceName, sentCount, refusedCount);
    zmq_close(socket);
    zmq_ctx_term(context);
    return 0;
}

static void printUsage(FILE *stream)
{
    (void) fprintf(
        stream,
        "usage: " CDEVICE_PROGRAM_NAME " [options]\n"
        "  --name NAME          name of the device, site<N>.dev<NNNN> "
        "(default " CDEVICE_DEFAULT_NAME ")\n"
        "  --live ENDPOINT      ingest XSUB of the proxy (default " CDEVICE_DEFAULT_LIVE ")\n"
        "  --keys DIR           key files of the device and the public key of the proxy, CURVE "
        "when given\n"
        "  --rate N             samples per second of every sensor, 1 to 1000 (default 1)\n"
        "  --count N            samples of every sensor, 0 until a stop (default 0)\n"
        "  --help               print this usage text and exit\n"
        "  --version            print the version and exit\n");
}

static int parseCommandLine(const int argc, const char *const argv[])
{
    // every option but --help and --version takes a value
    for (int index = 1; index < argc; ++index) {
        const char *option = argv[index];
        if (strcmp(option, "--help") == 0) {
            printUsage(stdout);
            return 0;
        }
        if (strcmp(option, "--version") == 0) {
            (void) printf("%s %s (%s)\n", CDEVICE_PROGRAM_NAME, APP_VERSION_STRING, APP_GIT_HASH);
            return 0;
        }
        const int known = strcmp(option, "--name") == 0 || strcmp(option, "--live") == 0
                          || strcmp(option, "--keys") == 0 || strcmp(option, "--rate") == 0
                          || strcmp(option, "--count") == 0;
        if (!known) {
            (void) fprintf(stderr, "unknown option: %s\n", option);
            printUsage(stderr);
            return CDEVICE_EXIT_MISUSE;
        }
        if (index + 1 >= argc) {
            (void) fprintf(stderr, "%s needs a value\n", option);
            printUsage(stderr);
            return CDEVICE_EXIT_MISUSE;
        }
        const char *value = argv[++index];

        // each value must be valid for its option
        int valid = 1;
        if (strcmp(option, "--name") == 0) {
            deviceName = value;
            valid = getDeviceNameValid(value);
        } else if (strcmp(option, "--live") == 0) {
            liveEndpoint = value;
        } else if (strcmp(option, "--keys") == 0) {
            keyDirectory = value;
        } else if (strcmp(option, "--rate") == 0) {
            valid = parseNumber(value, CDEVICE_MAXIMUM_RATE, &sampleRate) == 0 && sampleRate > 0;
        } else {
            valid = parseNumber(value, ULONG_MAX, &sampleCount) == 0;
        }
        if (!valid) {
            (void) fprintf(stderr, "%s has a wrong value: %s\n", option, value);
            printUsage(stderr);
            return CDEVICE_EXIT_MISUSE;
        }
    }
    return -1;
}

static int parseNumber(const char *text, const unsigned long maximum, unsigned long *number)
{
    // only digits, within the maximum
    if (text[0] < '0' || text[0] > '9') {
        return -1;
    }
    char *end = NULL;
    errno = 0;
    const unsigned long parsed = strtoul(text, &end, 10);
    if (errno != 0 || *end != '\0' || parsed > maximum) {
        return -1;
    }
    *number = parsed;
    return 0;
}

static int getDeviceNameValid(const char *name)
{
    // site and one to three digits
    const size_t size = strlen(name);
    if (size > CDEVICE_MAXIMUM_NAME_SIZE || strncmp(name, "site", 4) != 0) {
        return 0;
    }
    size_t index = 4;
    while (index < size && index < 7 && name[index] >= '0' && name[index] <= '9') {
        ++index;
    }
    if (index == 4 || strncmp(name + index, ".dev", 4) != 0) {
        return 0;
    }

    // dev and exactly four digits
    index += 4;
    if (size != index + 4) {
        return 0;
    }
    for (; index < size; ++index) {
        if (name[index] < '0' || name[index] > '9') {
            return 0;
        }
    }
    return 1;
}

static int readKeyLines(const char *path, char keys[][CDEVICE_KEY_SIZE + 1], const int lineCount)
{
    // every line holds one key of 40 Z85 characters
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return -1;
    }
    int result = 0;
    for (int line = 0; line < lineCount && result == 0; ++line) {
        char text[CDEVICE_KEY_SIZE + 3] = {0};
        if (fgets(text, sizeof(text), file) == NULL || strlen(text) < CDEVICE_KEY_SIZE) {
            result = -1;
        } else {
            memcpy(keys[line], text, CDEVICE_KEY_SIZE);
            keys[line][CDEVICE_KEY_SIZE] = '\0';
        }
        wipeMemory(text, sizeof(text));
    }
    (void) fclose(file);
    return result;
}

static int setCurveOptions(void *socket)
{
    // the key name of a device is its name with an underscore for the dot
    char keyName[CDEVICE_MAXIMUM_NAME_SIZE + 1];
    (void) snprintf(keyName, sizeof(keyName), "%s", deviceName);
    *strchr(keyName, '.') = '_';

    // the device pair and the public key of the proxy
    char pairPath[CDEVICE_MAXIMUM_PATH_SIZE];
    char proxyPath[CDEVICE_MAXIMUM_PATH_SIZE];
    char deviceKeys[2][CDEVICE_KEY_SIZE + 1];
    char proxyKeys[1][CDEVICE_KEY_SIZE + 1];
    const int pairSize = snprintf(pairPath,
                                  sizeof(pairPath),
                                  "%s/%s.key_secret",
                                  keyDirectory,
                                  keyName);
    const int proxySize = snprintf(proxyPath,
                                   sizeof(proxyPath),
                                   "%s/%s.key",
                                   keyDirectory,
                                   CDEVICE_PROXY_KEY_NAME);
    int result = -1;
    if (pairSize < 0 || (size_t) pairSize >= sizeof(pairPath)
        || readKeyLines(pairPath, deviceKeys, 2) != 0) {
        (void) fprintf(stderr, "the key pair %s can not be read from %s\n", keyName, keyDirectory);
    } else if (proxySize < 0 || (size_t) proxySize >= sizeof(proxyPath)
               || readKeyLines(proxyPath, proxyKeys, 1) != 0) {
        (void) fprintf(stderr,
                       "the public key %s can not be read from %s\n",
                       CDEVICE_PROXY_KEY_NAME,
                       keyDirectory);
    } else if (zmq_setsockopt(socket, ZMQ_CURVE_SERVERKEY, proxyKeys[0], CDEVICE_KEY_SIZE) != 0
               || zmq_setsockopt(socket, ZMQ_CURVE_PUBLICKEY, deviceKeys[0], CDEVICE_KEY_SIZE) != 0
               || zmq_setsockopt(socket, ZMQ_CURVE_SECRETKEY, deviceKeys[1], CDEVICE_KEY_SIZE)
                      != 0) {
        (void) fprintf(stderr,
                       "the keys in %s are no CURVE keys: %s\n",
                       keyDirectory,
                       zmq_strerror(zmq_errno()));
    } else {
        result = 0;
    }

    // libzmq keeps its own copy of the pair
    wipeMemory(deviceKeys, sizeof(deviceKeys));
    return result;
}

static void wipeMemory(void *data, const size_t size)
{
    // the compiler drops a memset on memory that nobody reads again, a volatile write stays
    volatile unsigned char *bytes = (volatile unsigned char *) data;
    for (size_t index = 0; index < size; ++index) {
        bytes[index] = 0;
    }
}

static int64_t getWallTime(void)
{
    // seconds and microseconds of the system clock
    struct timeval timeValue;
    gettimeofday(&timeValue, NULL);
    return (int64_t) timeValue.tv_sec * 1000 + (int64_t) timeValue.tv_usec / 1000;
}

static double getSensorValue(const int sensorIndex, const unsigned long sampleIndex)
{
    // level and swing of temperature, humidity, pressure and voltage, one wave per minute at one sample a second
    static const double levels[CDEVICE_SENSOR_COUNT] = {21.5, 45.0, 1013.25, 12.0};
    static const double swings[CDEVICE_SENSOR_COUNT] = {2.0, 5.0, 3.0, 0.1};
    const double pi = 3.14159265358979323846;
    const double phase = 2.0 * pi * (double) (sampleIndex % 60) / 60.0;
    return levels[sensorIndex] + swings[sensorIndex] * sin(phase);
}

static void publishSample(void *socket, const int sensorIndex, const unsigned long sampleIndex)
{
    // the body of the sample, then the envelope with the sequence of the topic
    fleetClearBuffer(&bodyBuffer);
    fleetClearBuffer(&envelopeBuffer);
    const int64_t currentTime = getWallTime();
    const uint8_t sensorKind = (uint8_t) (sensorIndex + 1);
    if (fleetWriteSample(&bodyBuffer,
                         sensorKind,
                         currentTime,
                         getSensorValue(sensorIndex, sampleIndex),
                         0)
            != 0
        || fleetWriteEnvelope(&envelopeBuffer,
                              FLEET_RECORD_SAMPLE_MESSAGE_TYPE,
                              topicSequences[sensorIndex] + 1,
                              currentTime,
                              bodyBuffer.data,
                              bodyBuffer.size)
               != 0) {
        ++refusedCount;
        return;
    }

    // the topic frame and the envelope frame, libzmq copies both into its own messages
    const char *topic = topics[sensorIndex];
    if (zmq_send(socket, topic, strlen(topic), ZMQ_SNDMORE | ZMQ_DONTWAIT) < 0
        || zmq_send(socket, envelopeBuffer.data, envelopeBuffer.size, ZMQ_DONTWAIT) < 0) {
        ++refusedCount;
        return;
    }
    ++topicSequences[sensorIndex];
    ++sentCount;
}

static void onStopSignal(const int signalNumber)
{
    // the loop ends after its round
    (void) signalNumber;
    stopped = 1;
}
