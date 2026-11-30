#!/usr/bin/env python3
"""Synthetic APPEND/COPY/EXPUNGE and bounded index-lock recovery checks."""
import sys
sys.dont_write_bytecode=True
import json
import os
from pathlib import Path
import subprocess
import time
import qualify as q

assert Path('/qualification-image').exists() and not q.ROOT.exists()
assert sorted(p.name for p in Path('/sys/class/net').iterdir())==['lo']
q.ROOT.mkdir()
q.TEST_MESSAGES=100
q.populate()
q.RESULT={'checks':[],'measurements':{},'phase':'incremental native MIME'}
results={'checks':[],'timings':{}}
master=None
holders=[]

def check(name,value):
    if not value:raise AssertionError(name)
    results['checks'].append(name)
    print('PASS '+name,flush=True)

def append(c,number,marker):
    data=q.msg(number,body='<html><p>'+marker+'</p></html>').replace(b'text/plain',b'text/html')
    assert c.append('Large',None,None,data)[0]=='OK'

def hold(path,seconds):
    ack=q.ROOT/'lock-ready'
    ack.unlink(missing_ok=True)
    p=subprocess.Popen(['/out/hold-index-lock',str(path),str(seconds)])
    holders.append(p)
    for _ in range(200):
        if ack.exists():return p
        if p.poll() is not None:raise RuntimeError('Synthetic lock holder failed')
        time.sleep(.01)
    raise RuntimeError('Synthetic lock acquisition timeout')

try:
    master=q.start(True)
    q.command(['doveadm','-c',str(q.ROOT/'dovecot.conf'),'index','-u',q.USER,'Large'])
    c=q.connect()
    paths=[p for p in (q.ROOT/'mail'/q.USER/'Maildir/xapian-indexes').glob('db_*') if p.is_dir()]
    assert len(paths)==1
    database=paths[0]
    p=hold(database,2)
    append(c,9001,'shortlockneedle')
    assert p.poll() is None
    t=time.monotonic();uids,_=q.search(c,['BODY','shortlockneedle'])
    results['timings']['short_lock_seconds']=time.monotonic()-t
    p.wait(timeout=5)
    check('HTML APPEND indexes after short competing-writer lock',len(uids)==1)
    p=hold(database,12)
    append(c,9002,'longlockneedle')
    assert c.select('Large',readonly=True)[0]=='OK'
    t=time.monotonic();status,_=c.uid('SEARCH',None,'BODY','longlockneedle')
    results['timings']['lock_timeout_seconds']=time.monotonic()-t
    check('Long writer lock returns temporary failure within bounded time',status=='NO' and results['timings']['lock_timeout_seconds']<15)
    p.wait(timeout=8)
    c.logout();c=q.connect()
    new,_=q.search(c,['BODY','longlockneedle'])
    check('Retry after lock timeout indexes message without UID gap',len(new)==1)
    uid=next(iter(uids))
    c.select('Large',readonly=False)
    assert c.uid('COPY',uid,'Moved')[0]=='OK'
    check('Copied HTML message indexed in destination',len(q.search(c,['BODY','shortlockneedle'],'Moved')[0])==1)
    c.select('Large',readonly=False)
    assert c.uid('STORE',uid,'+FLAGS.SILENT','(\\Deleted)')[0]=='OK'
    assert c.uid('EXPUNGE',uid)[0]=='OK'
    check('Expunged HTML message absent from source',not q.search(c,['BODY','shortlockneedle'])[0])
    check('Destination copy survives source expunge',len(q.search(c,['BODY','shortlockneedle'],'Moved')[0])==1)
    c.logout()
    before=json.loads(q.command(['/out/check-index',str(database)]))
    p=hold(database,12)
    t=time.monotonic()
    stalled=subprocess.run(['doveadm','-c',str(q.ROOT/'dovecot.conf'),'fts','optimize','-u',q.USER],capture_output=True,timeout=16)
    results['timings']['maintenance_lock_timeout_seconds']=time.monotonic()-t
    check('Maintenance writer lock fails within bounded time',stalled.returncode!=0 and results['timings']['maintenance_lock_timeout_seconds']<15)
    check('Failed maintenance retains expunged index entry for retry',json.loads(q.command(['/out/check-index',str(database)]))['documents']==before['documents'])
    p.wait(timeout=8)
    q.command(['doveadm','-c',str(q.ROOT/'dovecot.conf'),'fts','optimize','-u',q.USER])
    after=json.loads(q.command(['/out/check-index',str(database)]))
    results['maintenance']={'before':before,'after':after}
    check('Maintenance removes expunged document from actual index',after['documents']==before['documents']-1)
    results['status']='passed'
except Exception as exc:
    results['status']='failed';results['error']=str(exc)
    raise
finally:
    for p in holders:
        if p.poll() is None:p.terminate();p.wait(timeout=5)
    if master and master.poll() is None:master.terminate();master.wait(timeout=20)
    Path('/out/incremental-native.json').write_text(json.dumps(results,indent=2)+'\n')
