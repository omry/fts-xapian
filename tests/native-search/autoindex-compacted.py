#!/usr/bin/env python3
"""Verify post-commit native-view indexing through Dovecot's indexer queue."""
import sys
sys.dont_write_bytecode=True
import json
from pathlib import Path
import time
import qualify as q
from compact_fixture import compact

assert Path('/qualification-image').is_dir() and not q.ROOT.exists()
assert sorted(p.name for p in Path('/sys/class/net').iterdir())==['lo']
q.ROOT.mkdir()
q.TEST_MESSAGES=100
q.populate()
q.RESULT={'checks':[],'measurements':{},'phase':'autoindex native MIME'}
configure=q.config
def config(fts):
    configure(fts)
    p=q.ROOT/'dovecot.conf'
    p.write_text(p.read_text().replace('fts_autoindex = no','fts_autoindex = yes'))
q.config=config
master=None
result={}
try:
    master=q.start(True)
    q.command(['doveadm','-c',str(q.ROOT/'dovecot.conf'),'index','-u',q.USER,'Large'])
    q.stop(master)
    database=next(p for p in (q.ROOT/'mail'/q.USER/'Maildir/xapian-indexes').glob('db_*') if p.is_dir())
    compact_result=compact(database)
    master=q.start(True)
    c=q.connect()
    payload=q.msg(8001,body='<html><p>autoindexhtmlneedle</p></html>').replace(b'text/plain',b'text/html')
    assert c.append('Large',None,None,payload)[0]=='OK'
    paths=[p for p in (q.ROOT/'mail'/q.USER/'Maildir/xapian-indexes').glob('db_*') if p.is_dir()]
    assert len(paths)==1
    # Observe the database without triggering a SEARCH or doveadm index.
    start=time.monotonic()
    for _ in range(200):
        counts=json.loads(q.command(['/out/check-index',str(paths[0])]))
        if counts['documents']==101:break
        time.sleep(.1)
    assert counts['documents']==101 and counts['qualified_documents']==101
    assert len(q.search(c,['BODY','autoindexhtmlneedle'])[0])==1
    c.logout()
    result={'status':'passed','post_commit_indexed_before_search':True,'documents':counts,'wait_seconds':time.monotonic()-start,'compaction':compact_result}
    print(json.dumps(result),flush=True)
finally:
    if master and master.poll() is None:master.terminate();master.wait(timeout=20)
    Path('/out/autoindex-native.json').write_text(json.dumps(result,indent=2)+'\n')
