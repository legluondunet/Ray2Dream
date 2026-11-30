#!/usr/bin/env python3
"""Convert the runtime's P6 PPM screenshots to PNG, using Python's standard library."""
import pathlib, struct, sys, zlib, zipfile

def chunk(kind, data):
    return struct.pack('>I',len(data))+kind+data+struct.pack('>I',zlib.crc32(kind+data)&0xffffffff)

def png(ppm):
    magic, dims, maxval, data = ppm.split(b'\n',3)
    if magic!=b'P6' or maxval!=b'255':
        raise ValueError('unsupported PPM')
    w,h=map(int,dims.split())
    if not (0<w<=4096 and 0<h<=4096 and len(data)==w*h*3):
        raise ValueError('invalid PPM size')
    rows=b''.join(b'\0'+data[i:i+w*3] for i in range(0,len(data),w*3))
    return b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',w,h,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(rows,6))+chunk(b'IEND',b'')

if __name__=='__main__':
    directory,out=map(pathlib.Path,sys.argv[1:])
    images=sorted(directory.glob('screenshot-*.ppm'))+sorted(directory.glob('capture-*.ppm'))
    if out.exists(): out.unlink()
    if not images:
        print('No automatic screenshot generated.')
        sys.exit(0)
    with zipfile.ZipFile(out,'w',zipfile.ZIP_DEFLATED) as z:
        for p in images:
            z.writestr(p.with_suffix('.png').name,png(p.read_bytes()))
    print(f'Wrote {out.name}: {len(images)} screenshots')
