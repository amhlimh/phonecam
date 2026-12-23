import SwiftUI
import AVFoundation

struct ContentView: View {
    @StateObject private var camera = CameraController()
    @State private var showManualEntry = false
    @State private var manualAddress = ""

    var body: some View {
        ZStack(alignment: .bottomLeading) {
            CameraPreview(camera: camera)
                .ignoresSafeArea()

            if camera.connectionState != .connected {
                Text("Hướng camera vào mã QR trên máy tính")
                    .font(.title3.bold())
                    .multilineTextAlignment(.center)
                    .padding(10)
                    .background(.black.opacity(0.55))
                    .foregroundColor(.white)
                    .cornerRadius(10)
                    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
                    .padding(.top, 24)
                    .padding(.horizontal)
            }

            VStack(alignment: .leading, spacing: 6) {
                Text(camera.status).font(.headline)
                if !camera.pcAddress.isEmpty { Text("Máy tính: \(camera.pcAddress)") }
                Text("Video: \(camera.videoSize)")
                // Two rows: four buttons side by side do not fit a portrait screen.
                HStack {
                    Button { camera.switchCamera() } label: {
                        buttonLabel(camera.usingFrontCamera ? "Camera sau" : "Camera trước")
                    }
                    Button { camera.rotate() } label: { buttonLabel("Xoay \(camera.rotationDegrees)°") }
                }
                .buttonStyle(.borderedProminent)
                HStack {
                    Button {
                        manualAddress = camera.pcAddress
                        showManualEntry = true
                    } label: { buttonLabel("Nhập IP") }
                    if !camera.pcAddress.isEmpty {
                        Button(role: .destructive) { camera.disconnect() } label: {
                            buttonLabel("Ngắt kết nối")
                        }
                    }
                }
                .buttonStyle(.borderedProminent)
            }
            .padding(12)
            .background(.black.opacity(0.55))
            .foregroundColor(.white)
            .cornerRadius(10)
            .padding()
        }
        .sheet(isPresented: $showManualEntry) {
            NavigationView {
                Form {
                    Section(footer: Text("Địa chỉ hiện trong cửa sổ PhoneCam trên máy tính, ví dụ 192.168.1.5 hoặc 192.168.1.5:8555")) {
                        TextField("192.168.1.5", text: $manualAddress)
                            .keyboardType(.numbersAndPunctuation)
                            .autocorrectionDisabled()
                            .textInputAutocapitalization(.never)
                    }
                }
                .navigationTitle("Kết nối máy tính")
                .toolbar {
                    ToolbarItem(placement: .cancellationAction) {
                        Button("Huỷ") { showManualEntry = false }
                    }
                    ToolbarItem(placement: .confirmationAction) {
                        Button("Kết nối") {
                            if let address = CameraController.parseAddress(manualAddress) {
                                camera.connect(host: address.0, port: address.1)
                            }
                            showManualEntry = false
                        }
                        .disabled(CameraController.parseAddress(manualAddress) == nil)
                    }
                }
            }
            .navigationViewStyle(.stack)
        }
        .statusBar(hidden: true)
        .onAppear {
            UIApplication.shared.isIdleTimerDisabled = true  // keep the screen on while streaming
            camera.start()
        }
    }

    private func buttonLabel(_ text: String) -> some View {
        Text(text).lineLimit(1).minimumScaleFactor(0.8).frame(maxWidth: .infinity)
    }
}

/// Live viewfinder on the phone, from the same capture session that feeds the encoder.
struct CameraPreview: UIViewRepresentable {
    let camera: CameraController

    final class PreviewView: UIView {
        override class var layerClass: AnyClass { AVCaptureVideoPreviewLayer.self }
        var previewLayer: AVCaptureVideoPreviewLayer { layer as! AVCaptureVideoPreviewLayer }
    }

    func makeUIView(context: Context) -> PreviewView {
        let v = PreviewView()
        v.previewLayer.session = camera.session
        v.previewLayer.videoGravity = .resizeAspect
        v.backgroundColor = .black
        // Rotate the viewfinder the same way the stream is rotated.
        camera.previewRotationHandler = { [weak v] orientation in
            guard let c = v?.previewLayer.connection else { return }
            CameraController.setOrientation(orientation, on: c)
        }
        camera.applyPreviewRotation()
        return v
    }

    func updateUIView(_ uiView: PreviewView, context: Context) {}
}
