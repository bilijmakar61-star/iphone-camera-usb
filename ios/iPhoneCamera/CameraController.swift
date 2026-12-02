import AVFoundation
import VideoToolbox
import SwiftUI

private final class VideoStream {
    let client: USBClient, mode: CameraMode
    let gate = DispatchSemaphore(value: 3)
    let output = DispatchQueue(label: "iPhoneCamera.output", qos: .userInitiated)
    var sequence: UInt64 = 0 // output queue only
    var bytes = 0, frames = 0
    var since = CACurrentMediaTime()
    init(client: USBClient, mode: CameraMode) { self.client = client; self.mode = mode }
}
private final class FrameTicket {
    let stream: VideoStream
    weak var camera: CameraController?
    init(_ stream: VideoStream, _ camera: CameraController) { self.stream = stream; self.camera = camera }
}

final class CameraController: NSObject, ObservableObject, AVCaptureVideoDataOutputSampleBufferDelegate {
    @Published var status = "Подключите iPhone к Windows кабелем USB-C"
    @Published var metrics = "Основная камера 1× · SDR · без звука"
    @Published var armed = false
    let session = AVCaptureSession()
    private let captureQueue = DispatchQueue(label: "iPhoneCamera.capture", qos: .userInitiated)
    private let server = USBServer()
    private var encoder: VTCompressionSession?
    private var stream: VideoStream?
    private var firstPTS: CMTime?
    private var observers: [NSObjectProtocol] = []
    override init() {
        super.init()
        server.onConnect = { [weak self] client, mode in self?.captureQueue.async { self?.begin(client, mode) } }
        server.onDisconnect = { [weak self] client in self?.captureQueue.async {
            guard let self = self, self.stream?.client === client else { return }
            self.stopCapture()
            DispatchQueue.main.async { self.status = "USB отключён. Ожидание Windows…" }
        } }
        observers.append(NotificationCenter.default.addObserver(forName: UIApplication.didEnterBackgroundNotification, object: nil, queue: .main) { [weak self] _ in
            self?.stop()
            self?.status = "Камера остановлена: приложение свёрнуто. Вернитесь и нажмите «Начать»."
        })
        observers.append(NotificationCenter.default.addObserver(forName: AVCaptureSession.wasInterruptedNotification, object: session, queue: nil) { [weak self] _ in
            self?.captureQueue.async {
                self?.stream?.client.error("Камера iPhone прервана системой. Оставьте приложение открытым.")
                self?.stopCapture()
            }
        })
        observers.append(NotificationCenter.default.addObserver(forName: AVCaptureSession.runtimeErrorNotification, object: session, queue: nil) { [weak self] _ in
            self?.captureQueue.async {
                self?.stream?.client.error("Ошибка камеры iPhone. Повторное подключение…")
                self?.stopCapture()
            }
        })
    }
    deinit { for o in observers { NotificationCenter.default.removeObserver(o) } }
    func start() {
        AVCaptureDevice.requestAccess(for: .video) { [weak self] granted in DispatchQueue.main.async {
            guard let self = self else { return }
            guard granted else { self.status = "Разрешите камеру: Настройки → iPhone Camera → Камера"; return }
            do { try self.server.start(); self.armed = true; UIApplication.shared.isIdleTimerDisabled = true; self.status = "Готово. Нажмите «Начать» в программе Windows." }
            catch { self.status = error.localizedDescription }
        } }
    }
    func stop() {
        server.stop(); armed = false; UIApplication.shared.isIdleTimerDisabled = false
        captureQueue.async { [weak self] in self?.stopCapture() }
        status = "Передача остановлена"
    }
    private func stopCapture() {
        stream?.client.close()
        if session.isRunning { session.stopRunning() }
        if let encoder = encoder {
            VTCompressionSessionCompleteFrames(encoder, untilPresentationTimeStamp: .invalid)
            VTCompressionSessionInvalidate(encoder)
        }
        encoder = nil; stream = nil; firstPTS = nil
    }
    private func os(_ status: OSStatus, _ name: String) throws {
        guard status == noErr else { throw CameraFailure("\(name): код \(status). Попробуйте 1080p.") }
    }
    private func begin(_ client: USBClient, _ m: CameraMode) {
        stopCapture()
        guard !client.isClosed else { return }
        do {
            guard let camera = AVCaptureDevice.default(.builtInWideAngleCamera, for: .video, position: .back) else { throw CameraFailure("Основная задняя камера недоступна") }
            let formats = camera.formats.filter {
                let d = CMVideoFormatDescriptionGetDimensions($0.formatDescription)
                return Int(d.width) == m.width && Int(d.height) == m.height && $0.supportedColorSpaces.contains(.sRGB) &&
                    $0.videoSupportedFrameRateRanges.contains { $0.minFrameRate <= Double(m.fps) && $0.maxFrameRate >= Double(m.fps) }
            }.sorted { !$0.isVideoBinned && $1.isVideoBinned }
            guard let format = formats.first else { throw CameraFailure("Камера не поддерживает настоящее \(m.width)×\(m.height) при \(m.fps) FPS в SDR") }
            session.beginConfiguration()
            do {
                for o in session.outputs { session.removeOutput(o) }
                for i in session.inputs { session.removeInput(i) }
                session.sessionPreset = .inputPriority
                session.automaticallyConfiguresCaptureDeviceForWideColor = false
                let input = try AVCaptureDeviceInput(device: camera)
                guard session.canAddInput(input) else { throw CameraFailure("Не удалось открыть камеру") }
                session.addInput(input)
                try camera.lockForConfiguration()
                camera.activeFormat = format
                camera.activeColorSpace = .sRGB
                camera.automaticallyAdjustsVideoHDREnabled = false
                if camera.isVideoHDREnabled { camera.isVideoHDREnabled = false }
                camera.videoZoomFactor = 1
                camera.activeVideoMinFrameDuration = CMTime(value: 1, timescale: Int32(m.fps))
                camera.activeVideoMaxFrameDuration = CMTime(value: 1, timescale: Int32(m.fps))
                if camera.isFocusModeSupported(.continuousAutoFocus) { camera.focusMode = .continuousAutoFocus }
                if camera.isExposureModeSupported(.continuousAutoExposure) { camera.exposureMode = .continuousAutoExposure }
                camera.unlockForConfiguration()
                let output = AVCaptureVideoDataOutput()
                output.videoSettings = [kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange]
                output.alwaysDiscardsLateVideoFrames = true
                output.setSampleBufferDelegate(self, queue: captureQueue)
                guard session.canAddOutput(output) else { throw CameraFailure("Вывод видеокадров недоступен") }
                session.addOutput(output)
                if let connection = output.connection(with: .video) {
                    if connection.isVideoOrientationSupported { connection.videoOrientation = .landscapeRight }
                    if connection.isVideoMirroringSupported { connection.isVideoMirrored = false }
                    if connection.isVideoStabilizationSupported { connection.preferredVideoStabilizationMode = .off }
                }
                session.commitConfiguration()
            } catch { session.commitConfiguration(); throw error }

            let specification = [kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder: true] as CFDictionary
            var compression: VTCompressionSession?
            try os(VTCompressionSessionCreate(allocator: kCFAllocatorDefault, width: Int32(m.width), height: Int32(m.height), codecType: kCMVideoCodecType_H264,
                                               encoderSpecification: specification, imageBufferAttributes: nil, compressedDataAllocator: nil,
                                               outputCallback: { _, ref, result, _, sample in
                guard let ref = ref else { return }
                let ticket = Unmanaged<FrameTicket>.fromOpaque(ref).takeRetainedValue()
                guard result == noErr, let sample = sample, CMSampleBufferDataIsReady(sample) else {
                    ticket.stream.gate.signal(); ticket.stream.client.error("Аппаратный кодировщик не выдал кадр"); return
                }
                if let camera = ticket.camera { camera.compressed(sample, ticket: ticket) }
                else { ticket.stream.gate.signal() }
            }, refcon: nil, compressionSessionOut: &compression), "Аппаратный H.264")
            guard let compression = compression else { throw CameraFailure("H.264 недоступен") }
            encoder = compression
            let properties: [CFString: Any] = [
                kVTCompressionPropertyKey_RealTime: true,
                kVTCompressionPropertyKey_AllowFrameReordering: false,
                kVTCompressionPropertyKey_ProfileLevel: kVTProfileLevel_H264_High_AutoLevel,
                kVTCompressionPropertyKey_AverageBitRate: m.bitrate,
                kVTCompressionPropertyKey_ExpectedFrameRate: m.fps,
                kVTCompressionPropertyKey_MaxKeyFrameInterval: m.fps,
                kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration: 1,
                kVTCompressionPropertyKey_ColorPrimaries: kCVImageBufferColorPrimaries_ITU_R_709_2,
                kVTCompressionPropertyKey_TransferFunction: kCVImageBufferTransferFunction_ITU_R_709_2,
                kVTCompressionPropertyKey_YCbCrMatrix: kCVImageBufferYCbCrMatrix_ITU_R_709_2
            ]
            try os(VTSessionSetProperties(compression, propertyDictionary: properties as CFDictionary), "Параметры H.264 SDR")
            try os(VTCompressionSessionPrepareToEncodeFrames(compression), "Подготовка H.264")
            var hardwareRef: Unmanaged<CFTypeRef>?
            try os(VTSessionCopyProperty(compression, key: kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder, allocator: nil, valueOut: &hardwareRef), "Проверка аппаратного кодировщика")
            let hardware = hardwareRef?.takeRetainedValue()
            guard (hardware as? NSNumber)?.boolValue == true else { throw CameraFailure("Аппаратное кодирование не подтверждено") }
            let video = VideoStream(client: client, mode: m)
            try client.packet(type: 2, payload: m.payload)
            stream = video; firstPTS = nil
            session.startRunning()
            DispatchQueue.main.async { self.status = "Передача по USB · основная камера 1× · аппаратный H.264 SDR" }
        } catch { client.error(error.localizedDescription); stopCapture(); DispatchQueue.main.async { self.status = error.localizedDescription } }
    }
    func captureOutput(_ output: AVCaptureOutput, didOutput sample: CMSampleBuffer, from connection: AVCaptureConnection) {
        guard let stream = stream, let encoder = encoder, !stream.client.isClosed,
              let image = CMSampleBufferGetImageBuffer(sample) else { return }
        guard CVPixelBufferGetWidth(image) == stream.mode.width, CVPixelBufferGetHeight(image) == stream.mode.height,
              CVPixelBufferGetPixelFormatType(image) == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange else {
            stream.client.error("Камера выдала другой размер или диапазон цвета; масштабирование не выполняется")
            stopCapture(); return
        }
        // Drop raw frames before encoding under backpressure, never break H.264 references.
        guard stream.gate.wait(timeout: .now()) == .success else { return }
        let pts = CMSampleBufferGetPresentationTimeStamp(sample)
        if firstPTS == nil { firstPTS = pts }
        let relative = CMTimeSubtract(pts, firstPTS!)
        let ticket = Unmanaged.passRetained(FrameTicket(stream, self)).toOpaque()
        let result = VTCompressionSessionEncodeFrame(encoder, imageBuffer: image, presentationTimeStamp: relative,
                                                     duration: CMTime(value: 1, timescale: Int32(stream.mode.fps)),
                                                     frameProperties: nil, sourceFrameRefcon: ticket, infoFlagsOut: nil)
        if result != noErr { Unmanaged<FrameTicket>.fromOpaque(ticket).release(); stream.gate.signal(); stream.client.error("Ошибка кодирования \(result)") }
    }
    private func compressed(_ sample: CMSampleBuffer, ticket: FrameTicket) {
        do {
            guard let block = CMSampleBufferGetDataBuffer(sample), let format = CMSampleBufferGetFormatDescription(sample) else { throw CameraFailure("Нет данных H.264") }
            let attachments = CMSampleBufferGetSampleAttachmentsArray(sample, createIfNecessary: false) as? [[CFString: Any]]
            let key = attachments?.first?[kCMSampleAttachmentKey_NotSync] as? Bool != true
            var annexB = Data(), parameterCount = 0, nalSize: Int32 = 0
            var pointer: UnsafePointer<UInt8>?, length = 0
            try os(CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, parameterSetIndex: 0, parameterSetPointerOut: &pointer,
                    parameterSetSizeOut: &length, parameterSetCountOut: &parameterCount, nalUnitHeaderLengthOut: &nalSize), "SPS")
            guard nalSize == 4 else { throw CameraFailure("Неподдерживаемая длина NAL") }
            if key {
                for index in 0..<parameterCount {
                    try os(CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, parameterSetIndex: index, parameterSetPointerOut: &pointer,
                            parameterSetSizeOut: &length, parameterSetCountOut: nil, nalUnitHeaderLengthOut: nil), "SPS/PPS")
                    guard let pointer = pointer else { throw CameraFailure("Пустой SPS/PPS") }
                    annexB.append(contentsOf: [0, 0, 0, 1]); annexB.append(pointer, count: length)
                }
            }
            let blockSize = CMBlockBufferGetDataLength(block)
            var avcc = Data(count: blockSize)
            let result = avcc.withUnsafeMutableBytes { CMBlockBufferCopyDataBytes(block, atOffset: 0, dataLength: blockSize, destination: $0.baseAddress!) }
            try os(result, "Чтение H.264")
            var offset = 0
            while offset + 4 <= avcc.count {
                let n = (Int(avcc[offset]) << 24) | (Int(avcc[offset+1]) << 16) | (Int(avcc[offset+2]) << 8) | Int(avcc[offset+3])
                offset += 4
                guard n > 0 && offset + n <= avcc.count else { throw CameraFailure("Повреждённый NAL") }
                annexB.append(contentsOf: [0, 0, 0, 1]); annexB.append(avcc.subdata(in: offset..<offset+n)); offset += n
            }
            guard offset == avcc.count else { throw CameraFailure("Неполный NAL") }
            let time = CMSampleBufferGetPresentationTimeStamp(sample).seconds
            let pts = UInt64(max(0, time * 1_000_000))
            let payload = annexB
            ticket.stream.output.async { [weak self] in
                let s = ticket.stream
                defer { s.gate.signal() }
                do {
                    try s.client.packet(type: 3, payload: payload, key: key, pts: pts, sequence: s.sequence)
                    s.sequence += 1; s.bytes += payload.count; s.frames += 1
                    let elapsed = CACurrentMediaTime() - s.since
                    if elapsed >= 1 {
                        let text = String(format: "%d×%d · %.1f FPS · %.1f Мбит/с", s.mode.width, s.mode.height, Double(s.frames)/elapsed, Double(s.bytes)*8/elapsed/1_000_000)
                        DispatchQueue.main.async { self?.metrics = text }
                        s.frames = 0; s.bytes = 0; s.since = CACurrentMediaTime()
                    }
                } catch { s.client.close() }
            }
        } catch { ticket.stream.gate.signal(); ticket.stream.client.error(error.localizedDescription) }
    }
}
