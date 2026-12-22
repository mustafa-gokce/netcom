// Go peer of tools/interop/peer_test.py: peer CASES_FILE RESULTS_FILE
//
// Reads every case with vmihailenco/msgpack, writes every value that the case allows, both under the defaults of the
// library and under the options that a netcom peer needs, and reports the values as tagged JSON.
package main

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"math"
	"math/big"
	"os"
	"reflect"
	"runtime"
	"runtime/debug"
	"time"

	"github.com/vmihailenco/msgpack/v5"
)

// extension type of the MessagePack timestamp, which the library reads as time.Time
const timestampType = -1

// Case is one case of cases.json.
type Case struct {
	Name  string          `json:"name"`
	Hex   string          `json:"hex"`
	Value json.RawMessage `json:"value"`
	Write bool            `json:"write"`
}

// Result is the outcome of one case: the tagged value that was read and the hex that was written, or their errors.
type Result struct {
	Read    interface{} `json:"read"`
	Written interface{} `json:"written,omitempty"`
}

// Opaque is an extension of a type that the program does not know, kept as its type and its bytes.
type Opaque struct {
	Type int8
	Data []byte
}

// EncodeMsgpack writes the extension again as it came.
func (opaque Opaque) EncodeMsgpack(encoder *msgpack.Encoder) error {
	if err := encoder.EncodeExtHeader(opaque.Type, len(opaque.Data)); err != nil {
		return err
	}
	_, err := encoder.Writer().Write(opaque.Data)
	return err
}

// Sample is the body of a fleet sample as netcom's MSGPACK_DEFINE_ARRAY writes it, an array of four fields.
type Sample struct {
	_msgpack     struct{} `msgpack:",as_array"`
	SensorKind   uint8
	SampleTime   time.Time
	Value        float64
	QualityFlags uint8
}

// SampleMap is the same sample without as_array, which the library writes as a map of the field names.
type SampleMap struct {
	SensorKind   uint8
	SampleTime   time.Time
	Value        float64
	QualityFlags uint8
}

// Configuration is a way to read and write: the defaults of the library or the options of a netcom peer.
type Configuration struct {
	name  string
	fixed bool
	setup func()
}

// getError returns the error text in the form that peer_test.py reads.
func getError(err error) map[string]string {
	return map[string]string{"error": err.Error()}
}

// getTagged returns the tagged JSON of a value that the library read.
func getTagged(value interface{}) interface{} {
	switch typed := value.(type) {
	case nil:
		return []interface{}{"nil"}
	case bool:
		return []interface{}{"bool", typed}
	case int8, int16, int32, int64, int, uint8, uint16, uint32, uint64, uint:
		return []interface{}{"int", fmt.Sprint(typed)}
	case float32:
		return getTagged(float64(typed))
	case float64:
		data := make([]byte, 8)
		binary.BigEndian.PutUint64(data, math.Float64bits(typed))
		return []interface{}{"float", hex.EncodeToString(data)}
	case string:
		return []interface{}{"str", hex.EncodeToString([]byte(typed))}
	case []byte:
		return []interface{}{"bin", hex.EncodeToString(typed)}
	case time.Time:
		return []interface{}{"timestamp", fmt.Sprint(typed.Unix()), typed.Nanosecond()}
	case Opaque:
		return []interface{}{"ext", typed.Type, hex.EncodeToString(typed.Data)}
	case []interface{}:
		elements := make([]interface{}, 0, len(typed))
		for _, element := range typed {
			elements = append(elements, getTagged(element))
		}
		return []interface{}{"array", elements}
	case map[string]interface{}:
		pairs := make([]interface{}, 0, len(typed))
		for key, element := range typed {
			pairs = append(pairs, []interface{}{getTagged(key), getTagged(element)})
		}
		return []interface{}{"map", pairs}
	case map[interface{}]interface{}:
		pairs := make([]interface{}, 0, len(typed))
		for key, element := range typed {
			pairs = append(pairs, []interface{}{getTagged(key), getTagged(element)})
		}
		return []interface{}{"map", pairs}
	}
	return []interface{}{"unknown", fmt.Sprintf("%T", value)}
}

// getValue returns the value that a Go program builds for tagged JSON: int64 or uint64, float64, string, []byte,
// time.Time, []interface{}, map[string]interface{} or map[interface{}]interface{} and Opaque.
func getValue(raw json.RawMessage) (interface{}, error) {
	var tagged []json.RawMessage
	if err := json.Unmarshal(raw, &tagged); err != nil {
		return nil, err
	}
	var kind string
	if err := json.Unmarshal(tagged[0], &kind); err != nil {
		return nil, err
	}
	switch kind {
	case "nil":
		return nil, nil
	case "bool":
		var value bool
		err := json.Unmarshal(tagged[1], &value)
		return value, err
	case "int":
		var text string
		if err := json.Unmarshal(tagged[1], &text); err != nil {
			return nil, err
		}
		number, _ := new(big.Int).SetString(text, 10)
		if number.IsInt64() {
			return number.Int64(), nil
		}
		return number.Uint64(), nil
	case "float", "str", "bin":
		var text string
		if err := json.Unmarshal(tagged[1], &text); err != nil {
			return nil, err
		}
		data, err := hex.DecodeString(text)
		if kind == "float" {
			return math.Float64frombits(binary.BigEndian.Uint64(data)), err
		}
		if kind == "str" {
			return string(data), err
		}
		return data, err
	case "timestamp":
		var text string
		var nanoseconds int64
		if err := json.Unmarshal(tagged[1], &text); err != nil {
			return nil, err
		}
		if err := json.Unmarshal(tagged[2], &nanoseconds); err != nil {
			return nil, err
		}
		seconds, _ := new(big.Int).SetString(text, 10)
		return time.Unix(seconds.Int64(), nanoseconds).UTC(), nil
	case "ext":
		var extensionType int8
		var text string
		if err := json.Unmarshal(tagged[1], &extensionType); err != nil {
			return nil, err
		}
		if err := json.Unmarshal(tagged[2], &text); err != nil {
			return nil, err
		}
		data, err := hex.DecodeString(text)
		return Opaque{Type: extensionType, Data: data}, err
	case "array":
		var elements []json.RawMessage
		if err := json.Unmarshal(tagged[1], &elements); err != nil {
			return nil, err
		}
		values := make([]interface{}, 0, len(elements))
		for _, element := range elements {
			value, err := getValue(element)
			if err != nil {
				return nil, err
			}
			values = append(values, value)
		}
		return values, nil
	}
	return getMap(tagged[1])
}

// getMap returns a map with string keys as map[string]interface{}, any other map as map[interface{}]interface{}.
func getMap(raw json.RawMessage) (interface{}, error) {
	var pairs [][]json.RawMessage
	if err := json.Unmarshal(raw, &pairs); err != nil {
		return nil, err
	}
	keys := make([]interface{}, 0, len(pairs))
	values := make([]interface{}, 0, len(pairs))
	stringKeys := true
	for _, pair := range pairs {
		key, err := getValue(pair[0])
		if err != nil {
			return nil, err
		}
		value, err := getValue(pair[1])
		if err != nil {
			return nil, err
		}
		if _, isString := key.(string); !isString {
			stringKeys = false
		}
		keys = append(keys, key)
		values = append(values, value)
	}
	if stringKeys {
		stringMap := make(map[string]interface{}, len(keys))
		for index, key := range keys {
			stringMap[key.(string)] = values[index]
		}
		return stringMap, nil
	}
	anyMap := make(map[interface{}]interface{}, len(keys))
	for index, key := range keys {
		anyMap[key] = values[index]
	}
	return anyMap, nil
}

// read decodes bytes into an interface{} under a configuration.
func read(data []byte, fixed bool) (interface{}, error) {
	decoder := msgpack.NewDecoder(bytes.NewReader(data))
	if fixed {
		decoder.SetMapDecoder(func(mapDecoder *msgpack.Decoder) (interface{}, error) {
			return mapDecoder.DecodeUntypedMap()
		})
	}
	var value interface{}
	if err := decoder.Decode(&value); err != nil {
		return nil, err
	}

	// netcom refuses bytes after the object
	if decoder.Buffered().(*bytes.Reader).Len() > 0 {
		return nil, fmt.Errorf("bytes after the object")
	}
	return value, nil
}

// write encodes a value under a configuration.
func write(value interface{}, fixed bool) ([]byte, error) {
	var buffer bytes.Buffer
	encoder := msgpack.NewEncoder(&buffer)
	if fixed {
		encoder.UseCompactInts(true)
		encoder.SetSortMapKeys(true)
	}
	err := encoder.Encode(value)
	return buffer.Bytes(), err
}

// registerOpaque registers a reader for every extension type but the timestamp, each read as an Opaque.
func registerOpaque() {
	for extensionType := math.MinInt8; extensionType <= math.MaxInt8; extensionType++ {
		if extensionType == timestampType {
			continue
		}
		wantedType := int8(extensionType)
		msgpack.RegisterExtDecoder(wantedType, Opaque{},
			func(decoder *msgpack.Decoder, value reflect.Value, size int) error {
				data := make([]byte, size)
				if err := decoder.ReadFull(data); err != nil {
					return err
				}
				value.Set(reflect.ValueOf(Opaque{Type: wantedType, Data: data}))
				return nil
			})
	}
}

// getShapes returns the fleet sample written through structs, with and without as_array and compact integers.
func getShapes(fleetSample []byte) map[string]interface{} {
	shapes := map[string]interface{}{}
	var sample Sample
	if err := msgpack.Unmarshal(fleetSample, &sample); err != nil {
		shapes["go as_array struct"] = map[string]interface{}{"read": getError(err)}
		return shapes
	}
	sampleMap := SampleMap{SensorKind: sample.SensorKind, SampleTime: sample.SampleTime, Value: sample.Value,
		QualityFlags: sample.QualityFlags}
	read := getTagged([]interface{}{sample.SensorKind, sample.SampleTime, sample.Value, sample.QualityFlags})
	for _, shape := range []struct {
		name  string
		value interface{}
		fixed bool
	}{
		{"go as_array struct", sample, false},
		{"go as_array struct fixed", sample, true},
		{"go struct without as_array", sampleMap, true},
	} {
		written, err := write(shape.value, shape.fixed)
		if err != nil {
			shapes[shape.name] = map[string]interface{}{"read": read, "written": getError(err)}
			continue
		}
		shapes[shape.name] = map[string]interface{}{"read": read, "written": hex.EncodeToString(written)}
	}
	return shapes
}

// getVersion returns the version of a module of the build.
func getVersion(path string) string {
	information, ok := debug.ReadBuildInfo()
	if !ok {
		return "unknown"
	}
	for _, module := range information.Deps {
		if module.Path == path {
			return module.Version
		}
	}
	return "unknown"
}

func main() {
	if len(os.Args) != 3 {
		fmt.Fprintln(os.Stderr, "usage: peer CASES_FILE RESULTS_FILE")
		os.Exit(64)
	}
	source, err := os.ReadFile(os.Args[1])
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	var cases []Case
	if err := json.Unmarshal(source, &cases); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	results := map[string]interface{}{
		"versions": map[string]string{
			"vmihailenco/msgpack": getVersion("github.com/vmihailenco/msgpack/v5"),
			"go":                  runtime.Version(),
		},
	}

	// the struct shapes against the fleet sample that netcom writes
	for _, entry := range cases {
		if entry.Name == "fleet sample-float" {
			data, _ := hex.DecodeString(entry.Hex)
			results["shapes"] = getShapes(data)
		}
	}

	// every case under every configuration, the opaque readers registered for the fixed one only
	configurations := map[string]interface{}{}
	for _, configuration := range []Configuration{
		{name: "vmihailenco/msgpack", fixed: false},
		{name: "vmihailenco/msgpack fixed", fixed: true, setup: registerOpaque},
	} {
		if configuration.setup != nil {
			configuration.setup()
		}
		outcome := map[string]Result{}
		for _, entry := range cases {
			data, _ := hex.DecodeString(entry.Hex)
			result := Result{}
			value, err := read(data, configuration.fixed)
			if err != nil {
				result.Read = getError(err)
			} else {
				result.Read = getTagged(value)
			}
			if entry.Write {
				value, err := getValue(entry.Value)
				if err == nil {
					var written []byte
					written, err = write(value, configuration.fixed)
					result.Written = hex.EncodeToString(written)
				}
				if err != nil {
					result.Written = getError(err)
				}
			}
			outcome[entry.Name] = result
		}
		configurations[configuration.name] = outcome
	}
	results["configurations"] = configurations
	output, err := json.Marshal(results)
	if err == nil {
		err = os.WriteFile(os.Args[2], output, 0o644)
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
