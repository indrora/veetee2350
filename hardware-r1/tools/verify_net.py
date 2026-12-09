import sys, json, collections
sys.path.insert(0,'/home/claude/proj/gen')
from sx import *
def load_net(path):
    t=parse(open(path).read())
    comps={}
    for c in find(first(t,'components'),'comp'):
        d={x[0]:x[1] for x in c if isinstance(x,list) and len(x)>1 and isinstance(x[1],str)}
        props={}
        for p in find(c,'property'):
            nm=first(p,'name'); vl=first(p,'value')
            if nm: props[nm[1]]=vl[1] if vl and len(vl)>1 else ''
        flds={}
        f=first(c,'fields')
        if f:
            for fl in find(f,'field'):
                flds[first(fl,'name')[1]]=fl[-1] if isinstance(fl[-1],str) else ''
        ts=first(c,'tstamps'); sp=first(c,'sheetpath')
        comps[d['ref']]=dict(value=d.get('value'),footprint=d.get('footprint'),fields=flds,props=props,
                             tstamps=ts[1:] if ts else [], sheetpath=(first(sp,'tstamps')[1] if sp else '/'), sheetname=(first(sp,'names')[1] if sp else '/'))
    nets={}
    for n in find(first(t,'nets'),'net'):
        name=first(n,'name')[1]
        nets[name]=[(first(x,'ref')[1],first(x,'pin')[1],(first(x,'pinfunction') or [0,''])[1],(first(x,'pintype') or [0,''])[1]) for x in find(n,'node')]
    return comps,nets
if __name__=='__main__':
    comps,nets=load_net(sys.argv[1] if len(sys.argv)>1 else '/tmp/design.net')
    golden=json.load(open('/home/claude/proj/gen/golden.json'))
    actual={}
    for name,nodes in nets.items():
        for r,p,_,_ in nodes: actual['%s.%s'%(r,p)]=name
    # partitions
    g=collections.defaultdict(set); a=collections.defaultdict(set)
    golden={k:v for k,v in golden.items() if v is not None}
    for k,v in golden.items(): g[v].add(k)
    for k,v in actual.items(): a[v].add(k)
    errs=0
    amap={}
    for gn,pins in sorted(g.items()):
        anets={actual.get(p,'<missing>') for p in pins}
        if len(anets)!=1:
            print('SPLIT golden net',gn,'->',{an:[p for p in pins if actual.get(p,'<missing>')==an] for an in anets}); errs+=1; continue
        an=anets.pop()
        extra=a[an]-pins
        if extra: print('MERGED: actual net',an,'has extra pins vs golden',gn,':',sorted(extra)); errs+=1
        amap[gn]=an
        base=an.split('/')[-1]
        if base!=gn and not an.startswith('Net-(') and not an.startswith('unconnected'): print('name differs: golden',gn,'actual',an)
    ungolden=[k for k in actual if k not in golden and not actual[k].startswith('unconnected-')]
    if ungolden: print('pins connected but not in golden:',sorted(ungolden)); errs+=1
    unconn=sorted(k for k,v in actual.items() if v.startswith('unconnected-'))
    print('unconnected pins (%d):'%len(unconn),' '.join(unconn))
    auto=[(gn,an) for gn,an in amap.items() if an.startswith('Net-(')]
    print('auto-named nets:',auto)
    print('components:',len(comps),' nets:',len(nets),' golden pins:',len(golden),' errors:',errs)
