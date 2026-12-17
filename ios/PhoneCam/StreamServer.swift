import Foundation
import Network

/// Waits for the PC on TCP port 8555 and sends it the raw H.264 Annex-B stream.
///
/// Protocol v0: no header, just the elementary stream (SPS/PPS before each key frame).
/// The Windows receiver and `ffplay -f h264 tcp://PHONE_IP:8555` can both read it.
/// One PC at a time; a new connection replaces the old one.
final class StreamServer {
    let port: UInt16
    /// Asked when the stream must restart from a key frame (new PC, or network too slow).
    var requestKeyFrame: (() -> Void)?
    /// Human-readable status, delivered on the main queue.
    var onStatus: ((String) -> Void)?

    private let queue = DispatchQueue(label: "stream-server")
    private var listener: NWListener?
    private var connection: NWConnection?
    private var waitingForKeyFrame = true
    private var bytesInFlight = 0
    /// About 1 second of video at 6 Mbit/s. Beyond this we drop frames instead of
    /// letting latency grow.
    private let maxBytesInFlight = 750_000

    init(port: UInt16 = 8555) { self.port = port }

    func start() {
        do {
            let params = NWParameters.tcp
            params.allowLocalEndpointReuse = true
            if let tcp = params.defaultProtocolStack.transportProtocol as? NWProtocolTCP.Options {
                tcp.noDelay = true
            }
            let l = try NWListener(using: params, on: NWEndpoint.Port(rawValue: port)!)
            l.newConnectionHandler = { [weak self] c in self?.accept(c) }
            l.stateUpdateHandler = { [weak self] state in
                guard let self else { return }
                switch state {
                case .ready: self.status("Chờ máy tính kết nối (cổng \(self.port))")
                case .failed(let e): self.status("Lỗi mạng: \(e)")
                default: break
                }
            }
            l.start(queue: queue)
            listener = l
        } catch {
            status("Không mở được cổng \(port): \(error)")
        }
    }

    func stop() {
        queue.async {
            self.connection?.cancel()
            self.connection = nil
            self.listener?.cancel()
            self.listener = nil
        }
    }

    /// Thread-safe; called for every encoded frame.
    func send(_ data: Data, isKeyFrame: Bool) {
        queue.async { self.sendOnQueue(data, isKeyFrame: isKeyFrame) }
    }

    private func sendOnQueue(_ data: Data, isKeyFrame: Bool) {
        guard let c = connection else { return }
        if waitingForKeyFrame {
            guard isKeyFrame else { return }
            waitingForKeyFrame = false
        }
        if bytesInFlight > maxBytesInFlight {
            waitingForKeyFrame = true
            requestKeyFrame?()
            return
        }
        bytesInFlight += data.count
        c.send(content: data, completion: .contentProcessed { [weak self] error in
            guard let self else { return }
            guard self.connection === c else { return }
            self.bytesInFlight -= data.count
            if error != nil { self.drop(c) }
        })
    }

    private func accept(_ c: NWConnection) {
        connection?.cancel()
        connection = c
        bytesInFlight = 0
        waitingForKeyFrame = true
        c.stateUpdateHandler = { [weak self, weak c] state in
            guard let self, let c else { return }
            switch state {
            case .ready:
                let who: String
                if case .hostPort(let host, _) = c.endpoint { who = "\(host)" } else { who = "\(c.endpoint)" }
                self.status("Đã kết nối: \(who)")
                self.requestKeyFrame?()
            case .failed, .cancelled:
                self.drop(c)
            default: break
            }
        }
        // We never expect data from the PC; reading lets us notice when it disconnects.
        receive(on: c)
        c.start(queue: queue)
    }

    private func receive(on c: NWConnection) {
        c.receive(minimumIncompleteLength: 1, maximumLength: 4096) { [weak self] _, _, isComplete, error in
            if isComplete || error != nil { self?.drop(c) } else { self?.receive(on: c) }
        }
    }

    private func drop(_ c: NWConnection) {
        guard connection === c else { return }
        c.cancel()
        connection = nil
        status("Mất kết nối. Chờ máy tính kết nối (cổng \(port))")
    }

    private func status(_ s: String) {
        DispatchQueue.main.async { self.onStatus?(s) }
    }
}
