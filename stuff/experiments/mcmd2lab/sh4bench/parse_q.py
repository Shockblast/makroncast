import re, sys, collections
log=sys.argv[1]
blocks={}
cur_sym=None; pcs=[]
trace_pc=collections.Counter()
def flush():
    global cur_sym,pcs
    if cur_sym is not None and pcs:
        blocks[pcs[0]]=(cur_sym,len(pcs))
    pcs=[]; cur_sym=None
with open(log,'r',errors='replace',buffering=1024*1024) as f:
    for line in f:
        if line.startswith('IN: '):
            flush(); cur_sym=line[4:].strip()
        elif cur_sym is not None and line.startswith('0x'):
            m=re.match(r'0x([0-9a-fA-F]+):',line)
            if m: pcs.append(int(m.group(1),16))
        elif line.startswith('Trace '):
            flush()
            m=re.search(r'\[[0-9a-fA-F]+/([0-9a-fA-F]+)/',line)
            if m: trace_pc[int(m.group(1),16)]+=1
        else:
            flush()
    flush()
dyn=collections.Counter(); traces=collections.Counter(); unmatched=0
for pc,cnt in trace_pc.items():
    b=blocks.get(pc)
    if b is None:
        unmatched+=cnt
    else:
        dyn[b[0]]+=b[1]*cnt; traces[b[0]]+=cnt
print('total_traces',sum(trace_pc.values()),'unmatched',unmatched)
for s,v in dyn.most_common(12):
    print(f'{s:35s} dinstr={v:12d} traces={traces[s]}')
