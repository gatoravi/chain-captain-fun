// Chain Captain: sends this Mac's sound to an M5Stack Chain Captain (Speaker tile) over Wi-Fi.
// Start: make BlackHole the default output, then ffmpeg captures it and sends RTP L16/48000/1 to captain.local:46000.
// Stop, quit or an ffmpeg failure: restore the previous output.
// Overrides for testing: open -a "Chain Captain" --args -host 192.168.1.50 -input "BlackHole 2ch"
import AVFoundation
import CoreAudio
import SwiftUI

// MARK: - Core Audio helpers

func address(_ sel: AudioObjectPropertySelector,
             _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> AudioObjectPropertyAddress {
    AudioObjectPropertyAddress(mSelector: sel, mScope: scope, mElement: kAudioObjectPropertyElementMain)
}
let systemObject = AudioObjectID(kAudioObjectSystemObject)

func deviceString(_ id: AudioObjectID, _ sel: AudioObjectPropertySelector) -> String? {
    var addr = address(sel), size = UInt32(MemoryLayout<CFString?>.size)
    var value: Unmanaged<CFString>?
    guard AudioObjectGetPropertyData(id, &addr, 0, nil, &size, &value) == noErr else { return nil }
    return value?.takeRetainedValue() as String?
}

struct Device {
    let id: AudioObjectID, uid: String, name: String, builtIn: Bool
}

func outputDevices() -> [Device] {
    var addr = address(kAudioHardwarePropertyDevices), size: UInt32 = 0
    guard AudioObjectGetPropertyDataSize(systemObject, &addr, 0, nil, &size) == noErr else { return [] }
    var ids = [AudioObjectID](repeating: 0, count: Int(size) / MemoryLayout<AudioObjectID>.size)
    guard AudioObjectGetPropertyData(systemObject, &addr, 0, nil, &size, &ids) == noErr else { return [] }
    return ids.compactMap { id in
        var streams = address(kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput), n: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(id, &streams, 0, nil, &n) == noErr, n > 0,
              let uid = deviceString(id, kAudioDevicePropertyDeviceUID),
              let name = deviceString(id, kAudioObjectPropertyName) else { return nil }
        var t = address(kAudioDevicePropertyTransportType), transport: UInt32 = 0, ts = UInt32(4)
        AudioObjectGetPropertyData(id, &t, 0, nil, &ts, &transport)
        return Device(id: id, uid: uid, name: name, builtIn: transport == kAudioDeviceTransportTypeBuiltIn)
    }
}

func defaultOutput() -> Device? {
    var addr = address(kAudioHardwarePropertyDefaultOutputDevice), id = AudioObjectID(0), size = UInt32(4)
    guard AudioObjectGetPropertyData(systemObject, &addr, 0, nil, &size, &id) == noErr else { return nil }
    return outputDevices().first { $0.id == id }
}

func setDefaultOutput(_ device: Device) -> Bool {
    var addr = address(kAudioHardwarePropertyDefaultOutputDevice), id = device.id
    return AudioObjectSetPropertyData(systemObject, &addr, 0, nil, UInt32(4), &id) == noErr
}

// MARK: - Sender

final class Sender: ObservableObject {
    enum State { case stopped, starting, sending }
    @Published var state = State.stopped
    @Published var error: String?
    @Published var reachable = true

    let host = UserDefaults.standard.string(forKey: "host") ?? "captain.local"
    let input = UserDefaults.standard.string(forKey: "input") ?? "BlackHole 2ch"
    private let store = UserDefaults.standard
    private let ffmpegPath = Bundle.main.bundlePath + "/Contents/MacOS/ffmpeg"
    private var process: Process?
    private var timer: Timer?

    init() {
        recover()
        if loopback == nil { error = missingDriver }
    }

    private var loopback: Device? { outputDevices().first { $0.name == input } }
    private var missingDriver: String {
        "\(input) isn't available. In Terminal, run: brew install blackhole-2ch, then restart the Mac."
    }

    // After a crash or force-quit: end our leftover ffmpeg and put the sound output back.
    private func recover() {
        let pid = pid_t(store.integer(forKey: "ffmpegPID"))
        if pid > 0 {
            var buf = [CChar](repeating: 0, count: 4096)
            if proc_pidpath(pid, &buf, UInt32(buf.count)) > 0, String(cString: buf) == ffmpegPath { kill(pid, SIGTERM) }
            store.removeObject(forKey: "ffmpegPID")
        }
        restoreOutput()
    }

    func start() {
        guard state == .stopped else { return }
        error = nil
        guard loopback != nil else { error = missingDriver; return }
        state = .starting
        AVCaptureDevice.requestAccess(for: .audio) { ok in
            DispatchQueue.main.async {
                guard self.state == .starting else { return }
                guard ok else {
                    self.fail("Microphone access is off, so macOS would only give silence. Turn it on in "
                        + "System Settings > Privacy & Security > Microphone, then reopen this app.")
                    return
                }
                self.ping { up in
                    guard self.state == .starting else { return }
                    if up { self.launch() } else {
                        self.fail("\(self.host) doesn't answer. Open the Speaker tile on the Captain, "
                            + "and check that it's on the same Wi-Fi as this Mac.")
                    }
                }
            }
        }
    }

    func stop() {
        timer?.invalidate(); timer = nil
        let p = process
        process = nil               // marks the exit as expected
        if let p, p.isRunning { p.terminate() }
        store.removeObject(forKey: "ffmpegPID")
        restoreOutput()
        state = .stopped
    }

    private func fail(_ message: String) { stop(); error = message }

    private func launch() {
        let p = Process(), pipe = Pipe()
        p.executableURL = URL(fileURLWithPath: ffmpegPath)
        p.arguments = ["-hide_banner", "-nostdin", "-loglevel", "warning", "-f", "avfoundation", "-i", ":\(input)",
                       "-ac", "1", "-ar", "48000", "-c:a", "pcm_s16be", "-f", "rtp",
                       "rtp://\(host):46000?pkt_size=1292"]
        p.standardInput = FileHandle.nullDevice
        p.standardOutput = FileHandle.nullDevice
        p.standardError = pipe
        var log = ""                // only touched on the main queue
        pipe.fileHandleForReading.readabilityHandler = { h in
            let d = h.availableData
            if d.isEmpty { h.readabilityHandler = nil; return }
            DispatchQueue.main.async { log = String((log + String(decoding: d, as: UTF8.self)).suffix(400)) }
        }
        p.terminationHandler = { q in
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) {
                guard self.process === q else { return }
                self.fail("Sending stopped (ffmpeg exit \(q.terminationStatus)). "
                    + log.trimmingCharacters(in: .whitespacesAndNewlines))
            }
        }
        do { try p.run() } catch { fail("Couldn't start ffmpeg: \(error.localizedDescription)"); return }
        process = p
        store.set(Int(p.processIdentifier), forKey: "ffmpegPID")
        // Switch the output only once ffmpeg has stayed up for a moment.
        DispatchQueue.main.asyncAfter(deadline: .now() + 1) {
            guard self.process === p, p.isRunning else { return }
            guard let target = self.loopback else { self.fail(self.missingDriver); return }
            if let now = defaultOutput(), now.uid != target.uid { self.store.set(now.uid, forKey: "previousOutput") }
            else { self.store.set("", forKey: "previousOutput") }
            guard setDefaultOutput(target) else { self.fail("Couldn't switch the sound output."); return }
            self.reachable = true
            self.state = .sending
            self.timer = Timer.scheduledTimer(withTimeInterval: 10, repeats: true) { _ in
                self.ping { self.reachable = $0 }
            }
        }
    }

    // Leaves the output alone if the user has already picked another one.
    private func restoreOutput() {
        guard let uid = store.string(forKey: "previousOutput") else { return }
        store.removeObject(forKey: "previousOutput")
        guard defaultOutput()?.name == input else { return }
        let all = outputDevices()
        if let d = all.first(where: { $0.uid == uid }) ?? all.first(where: { $0.builtIn }) { _ = setDefaultOutput(d) }
    }

    private func ping(_ done: @escaping (Bool) -> Void) {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/sbin/ping")
        p.arguments = ["-c", "1", "-t", "3", host]
        p.standardOutput = FileHandle.nullDevice
        p.standardError = FileHandle.nullDevice
        p.terminationHandler = { q in DispatchQueue.main.async { done(q.terminationStatus == 0) } }
        do { try p.run() } catch { done(false) }
    }
}

// MARK: - UI

struct ContentView: View {
    @ObservedObject var sender: Sender
    var status: (String, Color) {
        switch sender.state {
        case .stopped: return ("Not sending", .secondary)
        case .starting: return ("Connecting…", .orange)
        case .sending: return sender.reachable ? ("Playing on the Captain", .green) : ("Captain isn't answering", .orange)
        }
    }
    var body: some View {
        VStack(spacing: 16) {
            HStack(spacing: 8) {
                Circle().fill(status.1).frame(width: 10, height: 10)
                Text(status.0).font(.headline)
            }
            Button { sender.state == .stopped ? sender.start() : sender.stop() } label: {
                Text(sender.state == .stopped ? "Start" : "Stop").frame(width: 140)
            }
            .controlSize(.large).keyboardShortcut(.defaultAction)
            if let e = sender.error {
                Text(e).font(.callout).foregroundColor(.red).textSelection(.enabled)
                    .multilineTextAlignment(.center).fixedSize(horizontal: false, vertical: true)
            } else {
                Text(sender.state == .sending ? "Your previous sound output comes back when you stop."
                                              : "Open the Speaker tile on the Captain first.")
                    .font(.callout).foregroundColor(.secondary)
            }
        }
        .padding(24).frame(width: 340)
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    let sender = Sender()
    private var term: DispatchSourceSignal?
    func applicationDidFinishLaunching(_ n: Notification) {
        signal(SIGTERM, SIG_IGN)    // turn a plain kill into a clean quit
        term = DispatchSource.makeSignalSource(signal: SIGTERM, queue: .main)
        term?.setEventHandler { NSApp.terminate(nil) }
        term?.resume()
    }
    func applicationWillTerminate(_ n: Notification) { sender.stop() }
    func applicationShouldTerminateAfterLastWindowClosed(_ app: NSApplication) -> Bool { false }
}

struct ChainCaptainApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) var delegate
    var body: some Scene {
        Window("Chain Captain", id: "main") { ContentView(sender: delegate.sender) }
            .windowResizability(.contentSize)
    }
}
ChainCaptainApp.main()
