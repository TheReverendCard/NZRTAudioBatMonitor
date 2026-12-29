from pathlib import Path
import runpy
probe = runpy.run_path(str(Path(__file__).resolve().parents[1]/'Check-MeshCore.py'))
class Port:
    buf=b''
    def write(self,data):
        assert data[:1]==b'<' and int.from_bytes(data[1:3],'little')==len(data)-3
        ans={22:b'\r'+bytes(59)+b'V3-MeshRX-01'+bytes(10),
             1:b'\x05'+bytes(47)+probe['struct'].pack('<IIBB',917375,62500,7,5),
             56:b'\x18\x02\x01'+bytes(27)}[data[3]]
        if data[3]==56:
            self.buf=b'>\x06\0\x88\xfa\xa6\x11\0\0'
        self.buf+=b'>'+len(ans).to_bytes(2,'little')+ans
    def read(self,n):
        b,self.buf=self.buf[:1],self.buf[1:]
        return b
probe['check'](Port(),1)
