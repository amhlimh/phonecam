import Foundation
import VideoToolbox
import CoreMedia

/// Hardware H.264 encoder (VideoToolbox) that outputs an Annex-B elementary stream:
/// every NAL unit starts with 00 00 00 01, and SPS/PPS are put in front of each key frame,
/// so a PC can join the stream at any key frame.
final class H264Encoder {
    /// Called on VideoToolbox's thread with one encoded frame.
    var onFrame: ((_ data: Data, _ isKeyFrame: Bool) -> Void)?

    private var session: VTCompressionSession?
    private var width: Int32 = 0
    private var height: Int32 = 0
    private let bitrate: Int
    private let fps: Int
    private var forceKeyFrame = true
    private let lock = NSLock()

    private static let startCode: [UInt8] = [0, 0, 0, 1]

    init(bitrate: Int = 6_000_000, fps: Int = 30) {
        self.bitrate = bitrate
        self.fps = fps
    }

    deinit { invalidate() }

    func requestKeyFrame() {
        lock.lock(); forceKeyFrame = true; lock.unlock()
    }

    func invalidate() {
        if let s = session {
            VTCompressionSessionCompleteFrames(s, untilPresentationTimeStamp: .invalid)
            VTCompressionSessionInvalidate(s)
        }
        session = nil
    }

    /// Call from the capture queue for each camera frame.
    func encode(_ sampleBuffer: CMSampleBuffer) {
        guard let pixelBuffer = CMSampleBufferGetImageBuffer(sampleBuffer) else { return }
        let w = Int32(CVPixelBufferGetWidth(pixelBuffer))
        let h = Int32(CVPixelBufferGetHeight(pixelBuffer))
        if session == nil || w != width || h != height {
            invalidate()
            guard makeSession(width: w, height: h) else { return }
        }
        guard let session else { return }

        lock.lock()
        let key = forceKeyFrame
        forceKeyFrame = false
        lock.unlock()
        let props: CFDictionary? = key ? [kVTEncodeFrameOptionKey_ForceKeyFrame as String: true] as CFDictionary : nil

        let pts = CMSampleBufferGetPresentationTimeStamp(sampleBuffer)
        VTCompressionSessionEncodeFrame(session, imageBuffer: pixelBuffer, presentationTimeStamp: pts,
                                        duration: .invalid, frameProperties: props,
                                        infoFlagsOut: nil) { [weak self] status, _, buffer in
            guard status == noErr, let buffer, let self else { return }
            self.handleEncoded(buffer)
        }
    }

    private func makeSession(width w: Int32, height h: Int32) -> Bool {
        var newSession: VTCompressionSession?
        let status = VTCompressionSessionCreate(allocator: nil, width: w, height: h,
                                                codecType: kCMVideoCodecType_H264,
                                                encoderSpecification: nil,
                                                imageBufferAttributes: nil,
                                                compressedDataAllocator: nil,
                                                outputCallback: nil, refcon: nil,
                                                compressionSessionOut: &newSession)
        guard status == noErr, let s = newSession else {
            NSLog("VTCompressionSessionCreate failed: \(status)")
            return false
        }
        func set(_ key: CFString, _ value: CFTypeRef) { VTSessionSetProperty(s, key: key, value: value) }
        set(kVTCompressionPropertyKey_RealTime, kCFBooleanTrue)
        // Baseline + no frame reordering = no B-frames = lowest latency.
        set(kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_Baseline_AutoLevel)
        set(kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse)
        set(kVTCompressionPropertyKey_AverageBitRate, bitrate as CFNumber)
        set(kVTCompressionPropertyKey_ExpectedFrameRate, fps as CFNumber)
        set(kVTCompressionPropertyKey_MaxKeyFrameInterval, fps as CFNumber)
        set(kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, 1 as CFNumber)
        VTCompressionSessionPrepareToEncodeFrames(s)
        session = s
        width = w
        height = h
        requestKeyFrame()
        return true
    }

    private func handleEncoded(_ buffer: CMSampleBuffer) {
        guard let block = CMSampleBufferGetDataBuffer(buffer) else { return }

        var isKeyFrame = true
        if let attachments = CMSampleBufferGetSampleAttachmentsArray(buffer, createIfNecessary: false)
            as? [[CFString: Any]], let first = attachments.first,
           let notSync = first[kCMSampleAttachmentKey_NotSync] as? Bool {
            isKeyFrame = !notSync
        }

        var out = Data()
        if isKeyFrame, let format = CMSampleBufferGetFormatDescription(buffer) {
            // Index 0 = SPS, 1 = PPS.
            for i in 0..<2 {
                var ptr: UnsafePointer<UInt8>?
                var size = 0
                if CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
                    format, parameterSetIndex: i, parameterSetPointerOut: &ptr,
                    parameterSetSizeOut: &size, parameterSetCountOut: nil,
                    nalUnitHeaderLengthOut: nil) == noErr, let ptr {
                    out.append(contentsOf: H264Encoder.startCode)
                    out.append(ptr, count: size)
                }
            }
        }

        // VideoToolbox gives AVCC (4-byte big-endian length before each NAL unit);
        // replace every length with a start code.
        var totalLength = 0
        var dataPointer: UnsafeMutablePointer<CChar>?
        guard CMBlockBufferGetDataPointer(block, atOffset: 0, lengthAtOffsetOut: nil,
                                          totalLengthOut: &totalLength,
                                          dataPointerOut: &dataPointer) == noErr,
              let dataPointer else { return }
        let bytes = UnsafeRawPointer(dataPointer)
        var offset = 0
        while offset + 4 <= totalLength {
            let nalLength = Int(bytes.loadUnaligned(fromByteOffset: offset, as: UInt32.self).bigEndian)
            offset += 4
            guard nalLength > 0, offset + nalLength <= totalLength else { break }
            out.append(contentsOf: H264Encoder.startCode)
            out.append(bytes.advanced(by: offset).assumingMemoryBound(to: UInt8.self), count: nalLength)
            offset += nalLength
        }
        if !out.isEmpty { onFrame?(out, isKeyFrame) }
    }
}
