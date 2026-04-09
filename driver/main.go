package main

import (
	"encoding/binary"
	"flag"
	"fmt"
	"log"
	"math"
	"os"
	"os/signal"
	"sort"
	"strings"
	"sync/atomic"
	"syscall"
	"time"

	"github.com/faiface/beep"
	"github.com/faiface/beep/speaker"
	"go.bug.st/serial"
)

const (
	packetSync0           = 0xA5
	packetSync1           = 0x5A
	packetPayloadSize     = 8
	packetFrameSize       = 2 + packetPayloadSize
	maxPlayableFrequency  = 5000.0
	minPlayableFrequency  = 20.0
	outputSampleRate      = beep.SampleRate(44100)
	outputBufferDuration  = 60 * time.Millisecond
	serialStatusPrintRate = 250 * time.Millisecond
)

type toneProfile struct {
	ToneValue     uint8
	Name          string
	Harmonics     []float64
	Sustain       float64
	DecayOnChange float64
	VibratoHz     float64
	VibratoDepth  float64
}

// Name -> tone value lookup table used by the -tone flag.
var toneNameToValue = map[string]uint8{
	"guitar":        1,
	"piano":         2,
	"flute":         3,
	"violin":        4,
	"raw":           5,
	"raw frequency": 5,
	"vocals":        6,
}

// Tone value -> instrument profile lookup table.
var toneValueToProfile = map[uint8]toneProfile{
	1: {
		ToneValue:     1,
		Name:          "Guitar",
		Harmonics:     []float64{1.00, 0.50, 0.25, 0.12, 0.05, 0.02}, // Bright fundamental, falling harmonics
		Sustain:       0.0,
		DecayOnChange: 0.99997, // Mellow decay factor (approx 2s half-life at 44.1kHz)
		VibratoHz:     0.0,
		VibratoDepth:  0.0,
	},
	2: {
		ToneValue:     2,
		Name:          "Piano",
		Harmonics:     []float64{1.00, 0.70, 0.40, 0.20, 0.10, 0.05, 0.02}, // Richer attack spectrum
		Sustain:       0.0,
		DecayOnChange: 0.99998, // Longer decay (approx 3s half-life)
		VibratoHz:     0.0,
		VibratoDepth:  0.0,
	},
	3: {
		ToneValue:     3,
		Name:          "Flute",
		Harmonics:     []float64{1.00, 0.40, 0.10, 0.05}, // Almost pure sine with slight overtones
		Sustain:       1.0,                               // Continuous instrument
		DecayOnChange: 1.0,                               // Does not decay while note is held
		VibratoHz:     5.5,
		VibratoDepth:  0.015, // Soft, natural vibrato
	},
	4: {
		ToneValue:     4,
		Name:          "Violin",
		Harmonics:     []float64{1.00, 0.80, 0.50, 0.33, 0.25, 0.20, 0.14, 0.10}, // Approx 1/n amplitude (Sawtooth-like)
		Sustain:       1.0,                                                       // Continuous instrument
		DecayOnChange: 1.0,
		VibratoHz:     6.0,
		VibratoDepth:  0.02, // Expressive vibrato depth
	},
	5: {
		ToneValue:     5,
		Name:          "Raw Frequency",
		Harmonics:     []float64{1.00},
		Sustain:       1.0,
		DecayOnChange: 1.0,
		VibratoHz:     0.0,
		VibratoDepth:  0.0,
	},
	6: {
		ToneValue:     6,
		Name:          "Vocals",
		Harmonics:     []float64{1.00, 0.40, 0.60, 0.20, 0.30, 0.10}, // Formant-like bumps in overtones
		Sustain:       1.0,                                           // Continuous instrument
		DecayOnChange: 1.0,
		VibratoHz:     5.0,
		VibratoDepth:  0.025, // Slightly deeper vocal vibrato
	},
}

type serialPacket struct {
	ID          uint32
	FrequencyHz float64
}

type synthStreamer struct {
	profile      toneProfile
	frequency    *atomic.Uint64
	volume       float64
	sampleRate   float64
	phase        float64
	vibratoPhase float64
	envelope     float64
	lastFreq     float64
}

func newSynthStreamer(profile toneProfile, frequency *atomic.Uint64, volume float64, sampleRate float64) *synthStreamer {
	return &synthStreamer{
		profile:    profile,
		frequency:  frequency,
		volume:     volume,
		sampleRate: sampleRate,
		envelope:   1.0,
	}
}

func (s *synthStreamer) Stream(samples [][2]float64) (n int, ok bool) {
	for i := range samples {
		freq := math.Float64frombits(s.frequency.Load())
		if !isPlayableFrequency(freq) {
			samples[i][0] = 0
			samples[i][1] = 0
			continue
		}

		// Re-trigger envelope when note changes enough to sound like a new note.
		if math.Abs(freq-s.lastFreq) >= 0.5 {
			s.envelope = 1.0
			s.lastFreq = freq
		}

		vibratoFactor := 1.0
		if s.profile.VibratoDepth > 0 && s.profile.VibratoHz > 0 {
			vibratoFactor += s.profile.VibratoDepth * math.Sin(2*math.Pi*s.vibratoPhase)
			s.vibratoPhase += s.profile.VibratoHz / s.sampleRate
			if s.vibratoPhase >= 1.0 {
				s.vibratoPhase -= math.Floor(s.vibratoPhase)
			}
		}

		s.phase += (freq * vibratoFactor) / s.sampleRate
		if s.phase >= 1.0 {
			s.phase -= math.Floor(s.phase)
		}

		sample := 0.0
		for h, weight := range s.profile.Harmonics {
			if weight == 0.0 {
				continue
			}
			harmonic := float64(h + 1)
			sample += weight * math.Sin(2*math.Pi*s.phase*harmonic)
		}

		if s.profile.DecayOnChange > 0 && s.profile.DecayOnChange < 1 {
			s.envelope *= s.profile.DecayOnChange
			if s.envelope < s.profile.Sustain {
				s.envelope = s.profile.Sustain
			}
		} else {
			s.envelope = 1.0
		}

		sample *= s.envelope * s.volume
		if sample > 1.0 {
			sample = 1.0
		}
		if sample < -1.0 {
			sample = -1.0
		}

		samples[i][0] = sample
		samples[i][1] = sample
	}

	return len(samples), true
}

func (s *synthStreamer) Err() error {
	return nil
}

func resolveToneProfile(toneName string) (toneProfile, error) {
	normalized := strings.ToLower(strings.TrimSpace(toneName))
	toneValue, ok := toneNameToValue[normalized]
	if !ok {
		return toneProfile{}, fmt.Errorf("unsupported tone %q (use one of: %s)", toneName, strings.Join(availableToneNames(), ", "))
	}

	profile, ok := toneValueToProfile[toneValue]
	if !ok {
		return toneProfile{}, fmt.Errorf("tone value %d is not mapped to an instrument profile", toneValue)
	}

	return profile, nil
}

func availableToneNames() []string {
	// Canonical user-facing names from tone values.
	names := make([]string, 0, len(toneValueToProfile))
	for _, profile := range toneValueToProfile {
		names = append(names, strings.ToLower(profile.Name))
	}
	sort.Strings(names)
	return names
}

func printToneTable() {
	keys := make([]int, 0, len(toneValueToProfile))
	for toneValue := range toneValueToProfile {
		keys = append(keys, int(toneValue))
	}
	sort.Ints(keys)

	fmt.Println("Available tones:")
	for _, key := range keys {
		profile := toneValueToProfile[uint8(key)]
		fmt.Printf("  - %-13s tone value: %d\n", profile.Name, profile.ToneValue)
	}
}

func autoDetectPort() (string, error) {
	ports, err := serial.GetPortsList()
	if err != nil {
		return "", err
	}
	if len(ports) == 0 {
		return "", fmt.Errorf("no serial ports found; pass -port explicitly")
	}

	sort.Strings(ports)
	return ports[0], nil
}

func decodePacket(frame []byte) serialPacket {
	id := binary.LittleEndian.Uint32(frame[0:4])
	freqBits := binary.LittleEndian.Uint32(frame[4:8])
	freq := float64(math.Float32frombits(freqBits))

	return serialPacket{ID: id, FrequencyHz: freq}
}

func isPlayableFrequency(freq float64) bool {
	if math.IsNaN(freq) || math.IsInf(freq, 0) {
		return false
	}
	return freq >= minPlayableFrequency && freq <= maxPlayableFrequency
}

func isPortClosedError(err error) bool {
	if err == nil {
		return false
	}

	text := strings.ToLower(err.Error())
	return strings.Contains(text, "closed")
}

func readSerialPackets(port serial.Port, packets chan<- serialPacket) error {
	payload := make([]byte, packetPayloadSize)
	byteBuf := make([]byte, 1)
	syncState := 0

	for {
		n, err := port.Read(byteBuf)
		if err != nil {
			return err
		}
		if n == 0 {
			continue
		}

		b := byteBuf[0]
		switch syncState {
		case 0:
			if b == packetSync0 {
				syncState = 1
			}
			continue
		case 1:
			if b == packetSync1 {
				syncState = 2
			} else if b == packetSync0 {
				syncState = 1
			} else {
				syncState = 0
			}
			continue
		case 2:
			payload[0] = b
			for i := 1; i < packetPayloadSize; i++ {
				n, err := port.Read(byteBuf)
				if err != nil {
					return err
				}
				if n == 0 {
					i--
					continue
				}
				payload[i] = byteBuf[0]
			}
			syncState = 0
		}

		pkt := decodePacket(payload)
		if math.IsNaN(pkt.FrequencyHz) || math.IsInf(pkt.FrequencyHz, 0) {
			continue
		}

		packets <- pkt
	}
}

func main() {
	portFlag := flag.String("port", "", "Serial port name (example: COM3)")
	baudFlag := flag.Int("baud", 115200, "Serial baud rate")
	toneFlag := flag.String("tone", "raw", "Tone instrument: guitar, piano, flute, violin, raw, vocals")
	volumeFlag := flag.Float64("volume", 0.25, "Output volume from 0.0 to 1.0")
	listTonesFlag := flag.Bool("list-tones", false, "Print available instruments and tone values")
	flag.Parse()

	if *listTonesFlag {
		printToneTable()
		return
	}

	if *volumeFlag <= 0.0 || *volumeFlag > 1.0 {
		log.Fatalf("-volume must be in range (0.0, 1.0], got %.3f", *volumeFlag)
	}

	profile, err := resolveToneProfile(*toneFlag)
	if err != nil {
		log.Fatal(err)
	}

	portName := strings.TrimSpace(*portFlag)
	if portName == "" {
		portName, err = autoDetectPort()
		if err != nil {
			log.Fatal(err)
		}
	}

	serialMode := &serial.Mode{BaudRate: *baudFlag}
	port, err := serial.Open(portName, serialMode)
	if err != nil {
		log.Fatalf("failed to open serial port %s: %v", portName, err)
	}
	defer port.Close()

	var currentFrequencyBits atomic.Uint64
	currentFrequencyBits.Store(math.Float64bits(0))

	if err := speaker.Init(outputSampleRate, outputSampleRate.N(outputBufferDuration)); err != nil {
		log.Fatalf("failed to initialize audio output: %v", err)
	}
	speaker.Play(newSynthStreamer(profile, &currentFrequencyBits, *volumeFlag, float64(outputSampleRate)))

	log.Printf("Listening on %s @ %d baud", portName, *baudFlag)
	log.Printf("Instrument: %s (tone value %d)", profile.Name, profile.ToneValue)
	log.Printf("Packet format expected: [A5 5A][4-byte packet id little-endian][4-byte float frequency little-endian] (frame %d bytes)", packetFrameSize)

	packets := make(chan serialPacket, 128)
	errCh := make(chan error, 1)
	signals := make(chan os.Signal, 1)
	signal.Notify(signals, os.Interrupt, syscall.SIGTERM)

	go func() {
		errCh <- readSerialPackets(port, packets)
	}()

	var (
		haveLastPacketID bool
		lastPacketID     uint32
		lastStatusPrint  time.Time
	)

	for {
		select {
		case sig := <-signals:
			_ = port.Close()
			log.Printf("Received %v, exiting.", sig)
			return

		case err := <-errCh:
			if isPortClosedError(err) {
				return
			}
			log.Fatalf("serial read failed: %v", err)

		case pkt := <-packets:
			if isPlayableFrequency(pkt.FrequencyHz) {
				currentFrequencyBits.Store(math.Float64bits(pkt.FrequencyHz))
			} else {
				currentFrequencyBits.Store(math.Float64bits(0))
			}

			if haveLastPacketID {
				expected := lastPacketID + 1
				if pkt.ID != expected {
					if pkt.ID > lastPacketID {
						log.Printf("Packet jump detected: expected %d, got %d", expected, pkt.ID)
					} else {
						log.Printf("Packet out-of-order or reset: previous %d, got %d", lastPacketID, pkt.ID)
					}
				}
			}
			haveLastPacketID = true
			lastPacketID = pkt.ID

			if time.Since(lastStatusPrint) >= serialStatusPrintRate {
				log.Printf("Packet %d -> %.2f Hz", pkt.ID, pkt.FrequencyHz)
				lastStatusPrint = time.Now()
			}
		}
	}
}
