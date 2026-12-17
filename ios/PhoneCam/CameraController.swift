import AVFoundation
import UIKit

/// Owns the capture session, the encoder and the server, and glues them together.
final class CameraController: NSObject, ObservableObject, AVCaptureVideoDataOutputSampleBufferDelegate {
    @Published var status = "Đang khởi động…"
    @Published var videoSize = "-"
    @Published private(set) var usingFrontCamera = false

    let session = AVCaptureSession()
    private let captureQueue = DispatchQueue(label: "capture")
    private let encoder = H264Encoder(bitrate: 6_000_000, fps: 30)
    private let server = StreamServer(port: 8555)
    private var currentInput: AVCaptureDeviceInput?
    private let output = AVCaptureVideoDataOutput()

    var port: UInt16 { server.port }

    override init() {
        super.init()
        encoder.onFrame = { [weak self] data, key in self?.server.send(data, isKeyFrame: key) }
        server.requestKeyFrame = { [weak self] in self?.encoder.requestKeyFrame() }
        server.onStatus = { [weak self] s in self?.status = s }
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
                self.server.start()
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

    /// The app runs in landscape (home button / Dynamic Island on the right), and we want
    /// upright landscape frames for the PC.
    private func applyOrientation() {
        guard let connection = output.connection(with: .video) else { return }
        if #available(iOS 17.0, *) {
            if connection.isVideoRotationAngleSupported(0) { connection.videoRotationAngle = 0 }
        } else if connection.isVideoOrientationSupported {
            connection.videoOrientation = .landscapeRight
        }
        // Webcams are not mirrored; video apps mirror the self-view themselves.
        if connection.isVideoMirroringSupported {
            connection.automaticallyAdjustsVideoMirroring = false
            connection.isVideoMirrored = false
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
}
