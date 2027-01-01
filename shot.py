"""ppm -> png, standard library only"""
import sys,zlib,struct
for f in sys.argv[1:]:
    d=open(f,'rb').read(); h=d.split(b'\n',3); w,hh=map(int,h[1].split()); p=h[3]
    raw=b''.join(b'\0'+p[y*w*3:(y+1)*w*3] for y in range(hh)); c=lambda t,b: struct.pack('>I',len(b))+t+b+struct.pack('>I',zlib.crc32(t+b))
    open(f[:-3]+'png','wb').write(b'\x89PNG\r\n\x1a\n'+c(b'IHDR',struct.pack('>2I5B',w,hh,8,2,0,0,0))+c(b'IDAT',zlib.compress(raw,6))+c(b'IEND',b''))
