import AVFoundation
import UIKit

/// Owns the capture session, the encoder and the connection to the PC, and glues them
/// together. While not connected, the same camera also looks for the PC's QR code.
final class CameraController: NSObject, ObservableObject,
    AVCaptureVideoDataOutputSampleBufferDelegate, AVCaptureMetadataOutputObjectsDelegate {
    @Published var status = "Đang khởi động…"
    @Published var videoSize = "-"
    @Published private(set) var usingFrontCamera = false
    @Published private(set) var connectionState: StreamClient.State = .idle
    @Published private(set) var pcAddress = ""
    /// 0, 90, 180, 270 degrees. 0 = landscape, 90 = portrait. Persisted.
    @Published private(set) var rotationDegrees = 0

    let session = AVCaptureSession()
    private let captureQueue = DispatchQueue(label: "capture")
    private let encoder = H264Encoder(bitrate: 6_000_000, fps: 30)
    private let client = StreamClient()
    private var currentInput: AVCaptureDeviceInput?
    private let output = AVCaptureVideoDataOutput()
    private let qrOutput = AVCaptureMetadataOutput()

    static let defaultPort: UInt16 = 8555
    private let defaults = UserDefaults.standard

    override init() {
        super.init()
        rotationDegrees = defaults.integer(forKey: "rotationDegrees")  // 0 if unset
        encoder.onFrame = { [weak self] data, key in self?.client.send(data, isKeyFrame: key) }
        client.requestKeyFrame = { [weak self] in self?.encoder.requestKeyFrame() }
        client.onStateChange = { [weak self] state, message in
            self?.connectionState = state
            self?.status = message
        }
    }

    /// Connects to the PC and remembers it for next time.
    func connect(host: String, port: UInt16 = CameraController.defaultPort) {
        let host = host.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !host.isEmpty else { return }
        defaults.set(host, forKey: "pcHost")
        defaults.set(Int(port), forKey: "pcPort")
        pcAddress = "\(host):\(port)"
        client.connect(host: host, port: port)
    }

    func disconnect() {
        defaults.removeObject(forKey: "pcHost")
        pcAddress = ""
        client.disconnect()
    }

    /// Accepts "phonecam://192.168.1.5:8555" (from the PC's QR code), "192.168.1.5:8555"
    /// or just "192.168.1.5".
    static func parseAddress(_ text: String) -> (String, UInt16)? {
        var s = text.trimmingCharacters(in: .whitespacesAndNewlines)
        if s.lowercased().hasPrefix("phonecam://") { s = String(s.dropFirst("phonecam://".count)) }
        if s.hasSuffix("/") { s.removeLast() }
        let parts = s.split(separator: ":")
        guard let host = parts.first, !host.isEmpty, host != "?" else { return nil }
        var port = defaultPort
        if parts.count == 2 {
            guard let p = UInt16(parts[1]) else { return nil }
            port = p
        } else if parts.count > 2 {
            return nil
        }
        return (String(host), port)
    }

    func start() {
        AVCaptureDevice.requestAccess(for: .video) { granted in
            guard granted else {
                DispatchQueue.main.async { self.status = "Cần quyền camera (Cài đặt > PhoneCam)." }
                return
            }
            self.captureQueue.async {
                self.configureSession()
                self.session.startRunning()
            }
            DispatchQueue.main.async {
                if let host = self.defaults.string(forKey: "pcHost") {
                    let port = UInt16(clamping: self.defaults.integer(forKey: "pcPort"))
                    self.connect(host: host, port: port == 0 ? CameraController.defaultPort : port)
                } else {
                    self.status = "Quét mã QR trên máy tính để kết nối"
                }
            }
        }
    }

    func switchCamera() {
        captureQueue.async {
            self.session.beginConfiguration()
            if let input = self.currentInput { self.session.removeInput(input) }
            let front = !self.usingFrontCamera
            self.addCameraInput(front: front)
            self.applyOrientation()
            self.session.commitConfiguration()
            self.encoder.requestKeyFrame()
            DispatchQueue.main.async { self.usingFrontCamera = front }
        }
    }

    private func configureSession() {
        session.beginConfiguration()
        session.sessionPreset = .hd1280x720
        addCameraInput(front: false)

        output.videoSettings = [
            kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
        ]
        output.alwaysDiscardsLateVideoFrames = true
        output.setSampleBufferDelegate(self, queue: captureQueue)
        if session.canAddOutput(output) { session.addOutput(output) }
        if session.canAddOutput(qrOutput) {
            session.addOutput(qrOutput)
            qrOutput.setMetadataObjectsDelegate(self, queue: .main)
            if qrOutput.availableMetadataObjectTypes.contains(.qr) {
                qrOutput.metadataObjectTypes = [.qr]
            }
        }
        applyOrientation()
        session.commitConfiguration()
    }

    private func addCameraInput(front: Bool) {
        let position: AVCaptureDevice.Position = front ? .front : .back
        guard let device = AVCaptureDevice.default(.builtInWideAngleCamera, for: .video, position: position),
              let input = try? AVCaptureDeviceInput(device: device),
              session.canAddInput(input) else {
            DispatchQueue.main.async { self.status = "Không mở được camera." }
            return
        }
        session.addInput(input)
        currentInput = input
        // 30 fps.
        if (try? device.lockForConfiguration()) != nil {
            device.activeVideoMinFrameDuration = CMTime(value: 1, timescale: 30)
            device.activeVideoMaxFrameDuration = CMTime(value: 1, timescale: 30)
            device.unlockForConfiguration()
        }
    }

    /// Rotates the video 90° clockwise each tap: landscape → portrait → … The choice is
    /// remembered and applied to both the stream and the on-phone preview.
    func rotate() {
        rotationDegrees = (rotationDegrees + 90) % 360
        defaults.set(rotationDegrees, forKey: "rotationDegrees")
        captureQueue.async { self.applyOrientation() }
        applyPreviewRotation()
        encoder.requestKeyFrame()
    }

    /// Sends the frames to the PC already rotated the way the user chose, so the picture is
    /// upright on the computer whichever way they hold the phone. `rotationDegrees` is how
    /// much to turn the picture clockwise: 0 = landscape, 90 = portrait.
    private func applyOrientation() {
        guard let connection = output.connection(with: .video) else { return }
        // videoRotationAngle turns the picture counter-clockwise; the sensor's native
        // landscape is 0. 90 clockwise for the user = 270 here.
        let angle = CGFloat((360 - rotationDegrees) % 360)
        if #available(iOS 17.0, *) {
            if connection.isVideoRotationAngleSupported(angle) { connection.videoRotationAngle = angle }
        } else if connection.isVideoOrientationSupported {
            connection.videoOrientation = Self.legacyOrientation(rotationDegrees)
        }
        // Webcams are not mirrored; video apps mirror the self-view themselves.
        if connection.isVideoMirroringSupported {
            connection.automaticallyAdjustsVideoMirroring = false
            connection.isVideoMirrored = false
        }
    }

    func applyPreviewRotation() {
        DispatchQueue.main.async {
            self.previewRotationHandler?(CGFloat((360 - self.rotationDegrees) % 360),
                                         Self.legacyOrientation(self.rotationDegrees))
        }
    }

    /// Set by the preview view so rotation reaches the on-phone viewfinder too.
    var previewRotationHandler: ((_ angle: CGFloat, _ legacy: AVCaptureVideoOrientation) -> Void)?

    private static func legacyOrientation(_ degrees: Int) -> AVCaptureVideoOrientation {
        switch degrees {
        case 90: return .portrait
        case 180: return .landscapeLeft
        case 270: return .portraitUpsideDown
        default: return .landscapeRight
        }
    }

    // MARK: AVCaptureVideoDataOutputSampleBufferDelegate

    func captureOutput(_ output: AVCaptureOutput, didOutput sampleBuffer: CMSampleBuffer,
                       from connection: AVCaptureConnection) {
        if let pb = CMSampleBufferGetImageBuffer(sampleBuffer) {
            let size = "\(CVPixelBufferGetWidth(pb))x\(CVPixelBufferGetHeight(pb))"
            if size != lastSize {
                lastSize = size
                DispatchQueue.main.async { self.videoSize = size }
            }
        }
        encoder.encode(sampleBuffer)
    }

    private var lastSize = ""

    // MARK: AVCaptureMetadataOutputObjectsDelegate (QR scanning, main queue)

    func metadataOutput(_ output: AVCaptureMetadataOutput, didOutput metadataObjects: [AVMetadataObject],
                        from connection: AVCaptureConnection) {
        guard connectionState != .connected else { return }
        for case let code as AVMetadataMachineReadableCodeObject in metadataObjects {
            guard let text = code.stringValue, text.lowercased().hasPrefix("phonecam://"),
                  let address = CameraController.parseAddress(text) else { continue }
            let (host, port) = address
            if pcAddress == "\(host):\(port)" { return }  // already trying this PC
            UINotificationFeedbackGenerator().notificationOccurred(.success)
            connect(host: host, port: port)
            return
        }
    }
}
