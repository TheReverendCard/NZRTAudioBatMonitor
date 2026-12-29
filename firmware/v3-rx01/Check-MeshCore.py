"""Read-only bench check for RX01 CDC2. Requires pyserial. Never uploads firmware."""
import sys
import time
import struct

def read_exact(port, n, until):
    buf = bytearray()
    while len(buf) < n:
        if time.monotonic() >= until:
            raise TimeoutError("No complete RX01 response. Check CDC2 and close other serial tools on that port.")
        buf.extend(port.read(n-len(buf)))
    return bytes(buf)

def query(port, request, code):
    port.write(b'<' + struct.pack('<H', len(request)) + request)
    until = time.monotonic()+4
    while True:
        if read_exact(port, 1, until) != b'>':
            continue
        size = int.from_bytes(read_exact(port, 2, until), 'little')
        if not 1 <= size <= 176:
            raise ValueError("Unexpected framing. Check port.")
        frame = read_exact(port, size, until)
        if frame[0] == code:
            return frame
        if frame[0] == 136 and size >= 6:
            snr, rssi = struct.unpack_from('bb',frame,1)
            print(f"RX type={(frame[3]>>2)&15} RSSI={rssi} SNR={snr/4} dB")

def check(port, polls=60):
    info = query(port, bytes([22,10]), 13)
    if info[60:72] != b'V3-MeshRX-01':
        raise ValueError("Unexpected device. Stopping.")
    me = query(port, bytes([1])+bytes(7)+b'V3 bench', 5)
    if len(me)<58 or struct.unpack_from('<IIBB',me,48)!=(917375,62500,7,5):
        raise ValueError("Unexpected radio profile.")
    print("RX01 serial handshake passed. Check MC01 mode=NZ_RX rc=0 on CDC1 for radio status.")
    for i in range(polls):
        stats = query(port, bytes([56,2]), 24)
        if len(stats)!=30 or stats[1]!=2:
            raise ValueError("Unexpected stats.")
        print("Received %d, errors %d" % (int.from_bytes(stats[2:6],'little'),int.from_bytes(stats[26:30],'little')))
        if i+1<polls:
            time.sleep(2)

if __name__ == '__main__':
    import serial
    from serial.tools import list_ports
    if len(sys.argv)!=2:
        for p in list_ports.comports():
            print(p.device, p.description, p.hwid)
        sys.exit("Supply the second V3 USB serial port as the argument.")
    try:
        with serial.Serial(sys.argv[1],115200,timeout=0.2,write_timeout=1) as port:
            time.sleep(0.5)
            check(port)
    except KeyboardInterrupt:
        pass
    except (OSError,ValueError,struct.error) as err:
        sys.exit(str(err))
