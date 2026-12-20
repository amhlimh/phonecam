import Foundation
import Network

/// Connects to the PC receiver over Wi-Fi (TCP, default port 8555) and sends it the raw
/// H.264 Annex-B stream.
///
/// Protocol v1: each frame is [4-byte big-endian length][H.264 access unit, Annex-B], with
/// SPS/PPS in front of every key frame.
///
/// If the connection drops it retries every 2 seconds until `disconnect()` is called.
final class StreamClient {
    enum State: Equatable { case idle, connecting, connected }

    /// Asked when the stream must restart from a key frame (new connection, or network too slow).
    var requestKeyFrame: (() -> Void)?
    /// Called on the main queue.
    var onStateChange: ((State, String) -> Void)?

    private let queue = DispatchQueue(label: "stream-client")
    private var connection: NWConnection?
    private(set) var target: (host: String, port: UInt16)?
    private var waitingForKeyFrame = true
    private var bytesInFlight = 0
    private var isReady = false
    /// About 1 second of video at 6 Mbit/s. Beyond this we drop frames instead of letting
    /// latency grow.
    private let maxBytesInFlight = 750_000

    func connect(host: String, port: UInt16) {
        queue.async {
            self.target = (host, port)
            self.open()
        }
    }

    func disconnect() {
        queue.async {
            self.target = nil
            self.connection?.cancel()
            self.connection = nil
            self.isReady = false
            self.report(.idle, "Chưa kết nối")
        }
    }

    /// Thread-safe; called for every encoded frame.
    func send(_ data: Data, isKeyFrame: Bool) {
        queue.async { self.sendOnQueue(data, isKeyFrame: isKeyFrame) }
    }

    // MARK: - Private (all on `queue`)

    private func open() {
        connection?.cancel()
        isReady = false
        guard let target, let port = NWEndpoint.Port(rawValue: target.port) else { return }
        let tcp = NWProtocolTCP.Options()
        tcp.noDelay = true
        tcp.connectionTimeout = 5
        let c = NWConnection(host: NWEndpoint.Host(target.host), port: port,
                             using: NWParameters(tls: nil, tcp: tcp))
        connection = c
        report(.connecting, "Đang kết nối \(target.host):\(target.port)…")
        c.stateUpdateHandler = { [weak self, weak c] state in
            guard let self, let c, self.connection === c else { return }
            switch state {
            case .ready:
                self.isReady = true
                self.bytesInFlight = 0
                self.waitingForKeyFrame = true
                self.requestKeyFrame?()
                self.report(.connected, "Đã kết nối \(target.host)")
            case .waiting(let error), .failed(let error):
                self.retryLater("Không kết nối được (\(error.localizedDescription))")
            case .cancelled:
                break
            default:
                break
            }
        }
        receive(on: c)
        c.start(queue: queue)
    }

    private func retryLater(_ message: String) {
        connection?.cancel()
        connection = nil
        isReady = false
        guard let t = target else { return }
        report(.connecting, "\(message). Thử lại sau 2 giây…")
        queue.asyncAfter(deadline: .now() + 2) { [weak self] in
            guard let self, self.connection == nil, let now = self.target,
                  now.host == t.host, now.port == t.port else { return }
            self.open()
        }
    }

    /// The PC never sends data; reading lets us notice when it closes the connection.
    private func receive(on c: NWConnection) {
        c.receive(minimumIncompleteLength: 1, maximumLength: 4096) { [weak self] _, _, isComplete, error in
            guard let self, self.connection === c else { return }
            if isComplete || error != nil {
                self.retryLater("Máy tính đã ngắt kết nối")
            } else {
                self.receive(on: c)
            }
        }
    }

    private func sendOnQueue(_ data: Data, isKeyFrame: Bool) {
        guard isReady, let c = connection else { return }
        if waitingForKeyFrame {
            guard isKeyFrame else { return }
            waitingForKeyFrame = false
        }
        if bytesInFlight > maxBytesInFlight {
            waitingForKeyFrame = true
            requestKeyFrame?()
            return
        }
        // Protocol v1: 4-byte big-endian length, then the H.264 access unit. The receiver
        // reads whole frames, so a slow network never leaves it decoding a half-frame.
        let n = UInt32(data.count)
        // Each byte must be masked to 0...255; UInt8(n >> 8) without the mask traps on any
        // frame larger than 255 bytes (i.e. every real frame).
        var framed = Data([UInt8((n >> 24) & 0xff), UInt8((n >> 16) & 0xff),
                           UInt8((n >> 8) & 0xff), UInt8(n & 0xff)])
        framed.append(data)
        bytesInFlight += framed.count
        c.send(content: framed, completion: .contentProcessed { [weak self] error in
            guard let self, self.connection === c else { return }
            self.bytesInFlight -= framed.count
            if error != nil { self.retryLater("Lỗi gửi dữ liệu") }
        })
    }

    private func report(_ state: State, _ message: String) {
        DispatchQueue.main.async { self.onStateChange?(state, message) }
    }
}
