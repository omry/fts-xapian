#!/usr/bin/env python3
"""Guest-only synthetic test: exact index answers with source mail unreadable."""
import sys
sys.dont_write_bytecode=True
import json,os
from pathlib import Path
import qualify as q

assert Path('/qualification-image').exists() and not q.ROOT.exists()
assert sorted(p.name for p in Path('/sys/class/net').iterdir())==['lo']
q.ROOT.mkdir();q.TEST_MESSAGES=100;q.populate()
q.RESULT={'checks':[],'measurements':{},'phase':'exact proof with denied synthetic source'}
queries=[['BODY','needlealpha'],['BODY','dlealp'],['BODY','"alpha bravo"'],
         ['BODY','n'],['BODY','fluxabsentmarkerqzxv638927'],['NOT','BODY','needlealpha'],
         ['TEXT','needlealpha'],['TEXT','Subject']]
results={'checks':[]};expected=[];master=None;files=[]
try:
    master=q.start(False);c=q.connect()
    for query in queries:expected.append(q.search(c,query)[0])
    c.logout();q.stop(master)
    cap=q.ROOT/'mail'/q.USER/'Maildir/.Cap'
    for sub in ('cur','new','tmp'):(cap/sub).mkdir(parents=True)
    (cap/'cur/1800999999.proofcap:2,S').write_bytes(q.msg(9999,body='W'*1100000+' afterproofcapneedle'))
    for p in (cap,*cap.rglob('*')):os.chown(p,5000,5000)
    master=q.start(True)
    for box in ('Large','Cap'):q.command(['doveadm','-c',str(q.ROOT/'dovecot.conf'),'index','-u',q.USER,box])
    c=q.connect()
    for term in ('afterproofcapneedle','W'*300):
        assert q.search(c,['BODY',term],'Cap')[0]=={b'1'},'Accessible-source fallback positive control failed'
    c.logout()
    results['checks'].append('Proof-cap and long-query controls match native expectations while source is accessible')
    q.stop(master)
    files=[p for box in ('Large','Cap') for p in (q.ROOT/'mail'/q.USER/('Maildir/.'+box)/'cur').iterdir() if p.is_file()]
    for p in files:p.chmod(0)
    master=q.start(True);c=q.connect()
    for query,want in zip(queries,expected):
        ids,_=q.search(c,query);assert ids==want,'Exact index proof unexpectedly required source'
    results['checks'].append('Eight word/substring/phrase/short/NOT/TEXT searches match native with all101 source files unreadable after restart')
    c.select('Cap',readonly=True)
    status,data=c.uid('SEARCH',None,'BODY','afterproofcapneedle')
    assert status!='OK' or not data or data[0]!=b'1','Capped index incorrectly claimed complete proof'
    results['checks'].append('Proof-budget overflow retains native verification and cannot answer the denied source')
    status,data=c.uid('SEARCH',None,'BODY','W'*300)
    assert status!='OK' or not data or data[0]!=b'1','Over-limit query incorrectly bypassed verification'
    results['checks'].append('Queries longer than256 bytes retain verification')
    c.logout();q.stop(master)
    master=q.start(False);c=q.connect()
    c.select('Large',readonly=True)
    status,data=c.uid('SEARCH',None,'BODY','needlealpha')
    ids=set(data[0].split()) if status=='OK' and data and data[0] else set()
    assert status!='OK' or ids!=expected[0],'Denied-source negative control ineffective'
    results['checks'].append('Native-only BODY search fails to reproduce result with the same denied source')
    c.logout();results['status']='passed'
    print(json.dumps(results,indent=2),flush=True)
finally:
    if master and master.poll() is None:master.terminate();master.wait(timeout=20)
    for p in files:p.chmod(0o600)
    Path('/out/prove-without-mail.json').write_text(json.dumps(results,indent=2)+'\n')
