"""Bounded query expansion and TEXT newline-safety, synthetic source only."""
import sys
sys.dont_write_bytecode=True
from pathlib import Path
import json,os
import qualify as q
assert Path('/qualification-image').is_dir() and not q.ROOT.exists()
q.ROOT.mkdir();q.TEST_MESSAGES=600
original=q.msg
q.msg=lambda n,body=None:original(n,body=body if body is not None else 'capneedle%05d commonword'%n)
q.populate();master=None;result={'checks':[]};files=[]
for n in range(600):
    body=' '.join('AWORD%05d'%(n*14+j) for j in range(14))+' ZLATEPROOF%05d'%n
    p=q.ROOT/'mail'/q.USER/'Maildir/.Moved/cur'/('%08d.synthetic:2,S'%n)
    p.write_bytes(original(n,body));os.chown(p,5000,5000)
# A complete BODY does not establish complete malformed-header coverage.
p=q.ROOT/'mail'/q.USER/'Maildir/.Large/cur'/'99999999.synthetic:2,S'
p.write_bytes(b'From: sender@example.invalid\r\nSubject: partialheaderprobe');os.chown(p,5000,5000)
plan=[('Large',['BODY','capneedle']),('Large',['TEXT','capneedle']),('Large',['NOT','TEXT','capneedle']),('Moved',['BODY','lateproof']),('Moved',['TEXT','lateproof']),('Moved',['NOT','TEXT','lateproof']),('Large',['TEXT','partialheaderprobe']),('Large',['TEXT','absentkey'])]
expected=[]
def literal(c):
    assert c.select('Large',readonly=True)[0]=='OK'
    c.literal=b'8bit\r\n\r\ncapneedle'
    status,data=c.uid('SEARCH',None,'TEXT');assert status=='OK'
    return set(data[0].split()) if data and data[0] else set()
try:
    master=q.start(False);c=q.connect()
    for box,args in plan:expected.append(q.search(c,args,box)[0])
    boundary=literal(c);assert len(boundary)==600
    c.logout();q.stop(master)
    master=q.start(True)
    for box in ['Large','Moved']:q.command(['doveadm','-c',str(q.ROOT/'dovecot.conf'),'index','-u',q.USER,box])
    c=q.connect()
    for (box,args),want in zip(plan,expected):assert q.search(c,args,box)[0]==want
    assert literal(c)==boundary
    c.logout();q.stop(master)
    result['checks']+=['256 matching-term limit preserves all600 matches','8192 scanned-term limit preserves all600 late-word matches','TEXT header/body newline literal still matches all600 messages','Malformed EOF header agrees with native']
    files=list((q.ROOT/'mail'/q.USER/'Maildir/.Large/cur').iterdir())+list((q.ROOT/'mail'/q.USER/'Maildir/.Moved/cur').iterdir())
    for p in files:p.chmod(0)
    master=q.start(True);c=q.connect()
    for (box,args),want in zip(plan[:-1],expected[:-1]):assert q.search(c,args,box)[0]==want
    c.logout();result['checks'].append('Bounded/incomplete expansions remain exact with all1201 source files unreadable')
    result['status']='passed'
finally:
    if master and master.poll() is None:q.stop(master)
    for p in files:p.chmod(0o600)
    Path('/out/bounded-proofs.json').write_text(json.dumps(result,indent=2)+'\n')
print(json.dumps(result))
