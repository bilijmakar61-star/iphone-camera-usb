import SwiftUI
import AVFoundation

@main
struct iPhoneCameraApp: App {
    @StateObject private var camera = CameraController()
    var body: some Scene {
        WindowGroup {
            HStack(spacing: 20) {
                Preview(session: camera.session).aspectRatio(16/9, contentMode: .fit).background(Color.black)
                VStack(alignment: .leading, spacing: 18) {
                    Text("iPhone Camera").font(.title2.bold())
                    Text(camera.status).fixedSize(horizontal: false, vertical: true)
                    Text(camera.metrics).font(.callout).monospacedDigit()
                    Button(camera.armed ? "Остановить" : "Начать") { camera.armed ? camera.stop() : camera.start() }
                        .buttonStyle(.borderedProminent).controlSize(.large)
                    Text("Держите телефон горизонтально. Оставьте приложение открытым.").font(.footnote).foregroundStyle(.secondary)
                }.frame(width: 260)
            }.padding().preferredColorScheme(.dark)
        }
    }
}
private final class PreviewView: UIView {
    override class var layerClass: AnyClass { AVCaptureVideoPreviewLayer.self }
    var preview: AVCaptureVideoPreviewLayer { layer as! AVCaptureVideoPreviewLayer }
}
private struct Preview: UIViewRepresentable {
    let session: AVCaptureSession
    func makeUIView(context: Context) -> PreviewView {
        let view = PreviewView(); view.preview.session = session; view.preview.videoGravity = .resizeAspect
        return view
    }
    func updateUIView(_ view: PreviewView, context: Context) {
        if let c = view.preview.connection, c.isVideoOrientationSupported { c.videoOrientation = .landscapeRight }
    }
}
