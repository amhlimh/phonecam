import SwiftUI
import AVFoundation

struct ContentView: View {
    @StateObject private var camera = CameraController()
    @State private var addresses: [String] = []

    var body: some View {
        ZStack(alignment: .bottomLeading) {
            CameraPreview(session: camera.session)
                .ignoresSafeArea()

            VStack(alignment: .leading, spacing: 6) {
                Text("IP: \(addresses.isEmpty ? "chưa có Wi-Fi" : addresses.joined(separator: ", "))   Cổng: \(String(camera.port))")
                    .font(.headline)
                Text("Video: \(camera.videoSize)")
                Text(camera.status)
                Button(camera.usingFrontCamera ? "Dùng camera sau" : "Dùng camera trước") {
                    camera.switchCamera()
                }
                .buttonStyle(.borderedProminent)
            }
            .padding(12)
            .background(.black.opacity(0.55))
            .foregroundColor(.white)
            .cornerRadius(10)
            .padding()
        }
        .onAppear {
            UIApplication.shared.isIdleTimerDisabled = true  // keep the screen on while streaming
            addresses = NetworkInfo.localIPv4Addresses()
            camera.start()
        }
    }
}

/// Live viewfinder on the phone, from the same capture session that feeds the encoder.
struct CameraPreview: UIViewRepresentable {
    let session: AVCaptureSession

    final class PreviewView: UIView {
        override class var layerClass: AnyClass { AVCaptureVideoPreviewLayer.self }
        var previewLayer: AVCaptureVideoPreviewLayer { layer as! AVCaptureVideoPreviewLayer }
    }

    func makeUIView(context: Context) -> PreviewView {
        let v = PreviewView()
        v.previewLayer.session = session
        v.previewLayer.videoGravity = .resizeAspect
        v.backgroundColor = .black
        if let c = v.previewLayer.connection {
            if #available(iOS 17.0, *) {
                if c.isVideoRotationAngleSupported(0) { c.videoRotationAngle = 0 }
            } else if c.isVideoOrientationSupported {
                c.videoOrientation = .landscapeRight
            }
        }
        return v
    }

    func updateUIView(_ uiView: PreviewView, context: Context) {}
}
