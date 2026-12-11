// Renders a JSON event list through Apple's built-in DLS General MIDI synth (velocity-sensitive,
// the same synth the plug-in's preview uses) to a 16-bit stereo 44.1 kHz WAV, offline.
// Usage: render <events.json> <out.wav>
// events.json: {"duration": seconds, "events": [{"t": s, "type": "on"|"off"|"program", "channel": 0-15, "a": pitch|program, "b": velocity}]}
import AVFoundation

struct Event: Decodable { let t: Double; let type: String; let channel: Int; let a: Int; let b: Int }
struct Score: Decodable { let duration: Double; let events: [Event] }

let args = CommandLine.arguments
let score = try JSONDecoder().decode(Score.self, from: Data(contentsOf: URL(fileURLWithPath: args[1])))
let rate = 44100.0
let block: AVAudioFrameCount = 32

let engine = AVAudioEngine()
let synth = AVAudioUnitMIDIInstrument(audioComponentDescription: AudioComponentDescription(
    componentType: kAudioUnitType_MusicDevice, componentSubType: kAudioUnitSubType_DLSSynth,
    componentManufacturer: kAudioUnitManufacturer_Apple, componentFlags: 0, componentFlagsMask: 0))
engine.attach(synth)
let format = AVAudioFormat(standardFormatWithSampleRate: rate, channels: 2)!
engine.connect(synth, to: engine.mainMixerNode, format: format)
try engine.enableManualRenderingMode(.offline, format: format, maximumFrameCount: block)
try engine.start()

let settings: [String: Any] = [AVFormatIDKey: kAudioFormatLinearPCM, AVSampleRateKey: rate, AVNumberOfChannelsKey: 2,
                               AVLinearPCMBitDepthKey: 16, AVLinearPCMIsFloatKey: false, AVLinearPCMIsBigEndianKey: false]
let file = try AVAudioFile(forWriting: URL(fileURLWithPath: args[2]), settings: settings, commonFormat: .pcmFormatFloat32, interleaved: false)
let buffer = AVAudioPCMBuffer(pcmFormat: engine.manualRenderingFormat, frameCapacity: block)!
// Stable order: offs before ons at the same time, programs first.
let rank = ["program": 0, "off": 1, "on": 2]
let events = score.events.enumerated().sorted { ($0.element.t, rank[$0.element.type]!, $0.offset) < ($1.element.t, rank[$1.element.type]!, $1.offset) }.map { $0.element }
var next = 0
var peak: Float = 0
let total = AVAudioFramePosition(score.duration * rate)

while engine.manualRenderingSampleTime < total {
    let now = Double(engine.manualRenderingSampleTime) / rate
    while next < events.count && events[next].t < now + Double(block) / rate {
        let e = events[next]
        switch e.type {
        case "program": synth.sendProgramChange(UInt8(e.a), onChannel: UInt8(e.channel))
        case "on": synth.startNote(UInt8(e.a), withVelocity: UInt8(e.b), onChannel: UInt8(e.channel))
        default: synth.stopNote(UInt8(e.a), onChannel: UInt8(e.channel))
        }
        next += 1
    }
    guard try engine.renderOffline(block, to: buffer) == .success else { fatalError("render failed") }
    for c in 0..<2 { for i in 0..<Int(buffer.frameLength) { peak = max(peak, abs(buffer.floatChannelData![c][i])) } }
    try file.write(from: buffer)
}
print(String(format: "peak %.3f (%.1f dBFS)", peak, 20 * log10(max(peak, 1e-9))))

file.close()
