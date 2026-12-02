import Foundation
import Darwin

struct CameraFailure: LocalizedError {
    let message: String
    var errorDescription: String? { message }
    init(_ message: String) { self.message = message }
}

extension Data {
    mutating func appendLE<T: FixedWidthInteger>(_ n: T) {
        var value = n.littleEndian
        Swift.withUnsafeBytes(of: &value) { append(contentsOf: $0) }
    }
    func le<T: FixedWidthInteger>(_ offset: Int, _ type: T.Type) -> T {
        var result: T = 0
        for i in 0..<MemoryLayout<T>.size { result |= T(self[offset + i]) << (i * 8) }
        return result
    }
}

struct CameraMode {
    let width: Int, height: Int, fps: Int, bitrate: Int
    var valid: Bool {
        ((width == 3840 && height == 2160 && fps == 30) ||
         (width == 1920 && height == 1080 && (fps == 30 || fps == 60))) &&
        bitrate >= 8_000_000 && bitrate <= 80_000_000
    }
    var payload: Data {
        var d = Data()
        for v in [width, height, fps, bitrate, 0x34363248, 0] { d.appendLE(UInt32(v)) }
        return d
    }
}

final class USBClient {
    let fd: Int32
    private let lock = NSLock(), sendLock = NSLock()
    private var closed = false
    init(_ fd: Int32) {
        self.fd = fd
        var timeout = timeval(tv_sec: 2, tv_usec: 0)
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, socklen_t(MemoryLayout<timeval>.size))
        var one: Int32 = 1
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, socklen_t(MemoryLayout<Int32>.size))
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, socklen_t(MemoryLayout<Int32>.size))
    }
    deinit { Darwin.close(fd) }
    func close() {
        lock.lock(); defer { lock.unlock() }
        if !closed { closed = true; shutdown(fd, SHUT_RDWR) }
    }
    var isClosed: Bool { lock.lock(); defer { lock.unlock() }; return closed }
    func read(_ count: Int) throws -> Data {
        var d = Data(count: count)
        try d.withUnsafeMutableBytes { raw in
            var offset = 0
            while offset < count {
                let n = recv(fd, raw.baseAddress!.advanced(by: offset), count - offset, 0)
                if n < 0 && errno == EINTR { continue }
                guard n > 0 else { throw CameraFailure("USB-соединение закрыто") }
                offset += n
            }
        }
        return d
    }
    private func write(_ d: Data) throws {
        try d.withUnsafeBytes { raw in
            var offset = 0
            while offset < d.count {
                let n = send(fd, raw.baseAddress!.advanced(by: offset), d.count - offset, 0)
                if n < 0 && errno == EINTR { continue }
                guard n > 0 else { throw CameraFailure("Windows не принимает кадры; USB закрыт") }
                offset += n
            }
        }
    }
    func packet(type: UInt16, payload: Data = Data(), key: Bool = false, pts: UInt64 = 0, sequence: UInt64 = 0) throws {
        sendLock.lock(); defer { sendLock.unlock() }
        guard !isClosed else { throw CameraFailure("USB отключён") }
        var h = Data()
        h.appendLE(UInt32(0x4d414349)); h.appendLE(UInt16(1)); h.appendLE(type)
        h.appendLE(UInt32(payload.count)); h.appendLE(UInt32(key ? 1 : 0))
        h.appendLE(pts); h.appendLE(sequence)
        try write(h); if !payload.isEmpty { try write(payload) }
    }
    func error(_ text: String) { try? packet(type: 4, payload: Data(text.utf8)); close() }
}

final class USBServer {
    private let lock = NSLock()
    private var listener: Int32 = -1
    private var current: USBClient?
    var onConnect: ((USBClient, CameraMode) -> Void)?
    var onDisconnect: ((USBClient) -> Void)?
    func start() throws {
        stop()
        let fd = socket(AF_INET, SOCK_STREAM, 0)
        guard fd >= 0 else { throw CameraFailure("Не удалось создать USB TCP-сервер") }
        var one: Int32 = 1
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, socklen_t(MemoryLayout<Int32>.size))
        var address = sockaddr_in()
        address.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        address.sin_family = sa_family_t(AF_INET)
        address.sin_port = UInt16(49152).bigEndian
        // usbmux forwards to device localhost. Never listen on Wi-Fi/LAN interfaces.
        address.sin_addr.s_addr = inet_addr("127.0.0.1")
        let result = withUnsafePointer(to: &address) { p in
            p.withMemoryRebound(to: sockaddr.self, capacity: 1) { Darwin.bind(fd, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) }
        }
        guard result == 0, listen(fd, 2) == 0 else { Darwin.close(fd); throw CameraFailure("USB-порт 49152 недоступен") }
        lock.lock(); listener = fd; lock.unlock()
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            // This queue owns close(fd); stop() uses shutdown to unblock accept.
            defer { Darwin.close(fd) }
            while let self = self {
                self.lock.lock(); let listening = self.listener == fd; self.lock.unlock()
                if !listening { break }
                var ready = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
                if poll(&ready, 1, 200) <= 0 { continue }
                let connection = accept(fd, nil, nil)
                if connection < 0 { break }
                let client = USBClient(connection)
                self.lock.lock()
                guard self.listener == fd else { self.lock.unlock(); client.close(); break }
                self.current?.close(); self.current = client
                self.lock.unlock()
                DispatchQueue.global(qos: .userInitiated).async { [weak self] in
                    defer { client.close(); self?.onDisconnect?(client) }
                    do {
                        let h = try client.read(32)
                        guard h.le(0, UInt32.self) == 0x4d414349, h.le(4, UInt16.self) == 1,
                              h.le(6, UInt16.self) == 1, h.le(8, UInt32.self) == 24 else { throw CameraFailure("Несовместимая версия программы Windows") }
                        let d = try client.read(24)
                        let m = CameraMode(width: Int(d.le(0, UInt32.self)), height: Int(d.le(4, UInt32.self)),
                                           fps: Int(d.le(8, UInt32.self)), bitrate: Int(d.le(12, UInt32.self)))
                        guard m.valid, d.le(16, UInt32.self) == 0x34363248, d.le(20, UInt32.self) == 0 else { throw CameraFailure("Неподдерживаемый режим камеры") }
                        self?.onConnect?(client, m)
                        // Windows closes/shuts down the connection to stop. No other commands in v1.
                        _ = try client.read(1)
                    } catch { if !client.isClosed { client.error(error.localizedDescription) } }
                }
            }
        }
    }
    func stop() {
        lock.lock(); let fd = listener; listener = -1; current?.close(); current = nil; lock.unlock()
        if fd >= 0 { shutdown(fd, SHUT_RDWR) }
    }
    deinit { stop() }
}
