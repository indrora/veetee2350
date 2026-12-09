"""Write a copy of the board with all silkscreen removed (for clean 3D renders)."""
import sys; sys.path.insert(0,'/home/claude/proj/gen')
import sx
src,dst=sys.argv[1],sys.argv[2]
t=sx.parse(open(src).read())
SILK={'F.SilkS','B.SilkS','F.Silkscreen','B.Silkscreen'}
G=('fp_line','fp_rect','fp_circle','fp_arc','fp_poly','fp_text','gr_line','gr_text','gr_rect','gr_circle','gr_arc','gr_poly')
def layer_of(e):
    for c in e:
        if isinstance(c,list) and c and str(c[0])=='layer' and len(c)>1: return str(c[1]).strip('"')
def strip(node):
    out=[]
    for c in node:
        if isinstance(c,list) and c:
            h=str(c[0])
            if h in G and layer_of(c) in SILK: continue
            if h=='property' and layer_of(c) in SILK:
                c=[x for x in c if not (isinstance(x,list) and x and str(x[0])=='hide')]+[[sx.Sym('hide'),sx.Sym('yes')]]
            elif h=='footprint': c=strip(c)
        out.append(c)
    return out
open(dst,'w').write(sx.dump(strip(t)))
