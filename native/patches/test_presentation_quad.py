#!/usr/bin/env python3
"""CPU coverage check of the actual presenter shader's UV vertices and draw count."""
from pathlib import Path
import re
import sys
root = Path(__file__).resolve().parents[1] / 'vendor/dream-recomp/render'
shader = (root / 'shaders/present.vert').read_text()
cpp = (root / 'src/vk/present.cpp').read_text()
if 'corners[gl_VertexIndex]' in shader:
    body = re.search(r'corners\[6\]\s*=\s*vec2\[6\]\((.*?)\);', shader, re.S).group(1)
    uv = [(float(x), float(y)) for x,y in re.findall(r'vec2\(([^,]+),\s*([^\)]+)\)', body)]
else:
    assert 'gl_VertexIndex << 1' in shader
    uv = [(float((i<<1)&2), float(i&2)) for i in range(3)]
n = int(re.search(r'vkCmdDraw\(cmd, (\d+), 1, 0, 0\)',cpp).group(1))
assert n==len(uv) and n%3==0

def cross(a,b,p):
    return (b[0]-a[0])*(p[1]-a[1])-(b[1]-a[1])*(p[0]-a[0])
def inside(t,p):
    v = [cross(t[i],t[(i+1)%3],p) for i in range(3)]
    return all(x>=-1e-10 for x in v) or all(x<=1e-10 for x in v)

checks=0
for w,h in [(640,480),(960,720),(1600,926),(1920,1080),(2560,1080),(720,960),(800,800),(853,480),(320,240)]:
    s = min(w/640,h/480)
    dw,dh = 640*s,480*s
    left,top=(w-dw)/2,(h-dh)/2
    tris=[[(left+u*dw,top+v*dh) for u,v in uv[i:i+3]] for i in range(0,n,3)]
    for yi in range(37):
        for xi in range(53):
            x,y=(xi+0.37)*w/53,(yi+0.29)*h/37
            expected=left<=x<left+dw and top<=y<top+dh
            actual=any(inside(t,(x,y)) for t in tris)
            assert actual==expected, (w,h,x,y,expected,actual)
            checks+=1
print(f'PASS: {checks} coverage checks, {n} vertices, 9 window sizes')
