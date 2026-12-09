# minimal s-expression parser / serializer for KiCad files
class Sym(str):
    pass
def parse(s):
    i=0; n=len(s); stack=[[]]
    while i<n:
        c=s[i]
        if c=='(':
            stack.append([]); i+=1
        elif c==')':
            x=stack.pop(); stack[-1].append(x); i+=1
        elif c=='"':
            j=i+1; buf=[]
            while s[j]!='"':
                if s[j]=='\\':
                    j+=1
                    buf.append({'n':'\n','t':'\t'}.get(s[j],s[j]))
                else: buf.append(s[j])
                j+=1
            stack[-1].append(''.join(buf)); i=j+1
        elif c.isspace(): i+=1
        else:
            j=i
            while j<n and not s[j].isspace() and s[j] not in '()': j+=1
            stack[-1].append(Sym(s[i:j])); i=j
    return stack[0][0]
def q(s):
    return '"'+s.replace('\\','\\\\').replace('"','\\"').replace('\n','\\n')+'"'
def dump(x,ind=0):
    if isinstance(x,Sym): return str(x)
    if isinstance(x,str): return q(x)
    if isinstance(x,(int,float)):
        return ('%.4f'%x).rstrip('0').rstrip('.') if isinstance(x,float) else str(x)
    # list
    simple=all(not isinstance(e,list) for e in x)
    if simple: return '('+' '.join(dump(e) for e in x)+')'
    out='('+dump(x[0])
    k=1
    while k<len(x) and not isinstance(x[k],list):
        out+=' '+dump(x[k]); k+=1
    for e in x[k:]:
        out+='\n'+'\t'*(ind+1)+dump(e,ind+1)
    out+='\n'+'\t'*ind+')'
    return out
def find(node,key):
    return [e for e in node if isinstance(e,list) and e and e[0]==key]
def first(node,key,default=None):
    r=find(node,key)
    return r[0] if r else default
