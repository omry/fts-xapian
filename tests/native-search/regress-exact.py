#!/usr/bin/env python3
"""Compare native and FTS UID sets across adversarial synthetic search cases."""
import sys
sys.dont_write_bytecode = True
import qualify as q
from pathlib import Path
import base64
import itertools
import json
import os
import random
import shutil

assert Path('/qualification-image').is_dir() and not q.ROOT.exists()
assert sorted(p.name for p in Path('/sys/class/net').iterdir()) == ['lo']
assert set(sys.argv[1:]) <= {'--legacy-index', '--missing-dictionary'}
legacy = '--legacy-index' in sys.argv
missing_dictionary = '--missing-dictionary' in sys.argv
q.ROOT.mkdir()
q.command(['groupadd', '-g', '5000', 'fixturemail'])
q.command(['useradd', '-u', '5000', '-g', '5000', '-M', '-s', '/usr/sbin/nologin', 'fixturemail'])
corpus = [
 ('Synthetic report 97', 'needlealpha alpha bravo'),
 ('Synthetic report 970', 'ordinary bravo alpha'),
 ('Synthetic report 198', 'needlebravo alpha gap bravo'),
 ('Different item', 'ordinary rainbow'),
 ('Synthetic report 9', 'needlealpha red.green alpha  bravo'),
 ('Unicode', 'café CAFÉ שלום עולם Straße Ελληνικά ΟΣΑ ΑΒΟΣΑ 日本語'),
 ('Custom header', 'ordinary message'),
 ('HTML', '<p>htmlneedle red</p><b>green</b>'),
 ('Expansion cap', ' '.join('capneedle%04d' % n for n in range(1100))),
 ('Long word', 'start' + 'a' * 320 + 'tailuniqueneedle'),
 ('Lines', 'line one\r\nline two'),
 ('Addresses', 'ordinary message'),
 ('Encoded', 'encodedneedle alpha bravo'),
 ('Multipart', 'partneedle alpha bravo'),
 ('HTML attributes', '<html><style>.cssneedle{color:red}</style><p class="attrneedle">cafe&#233; entityprobe</p><!--commentneedle--></html>'),
 ('Address comments', 'ordinary addressprobe'),
 ('Folded header', 'ordinary foldedprobe'),
 ('HTML charset', '<p>caf\u00e9 charsetneedle</p>'),
 ('Long split word', 'splitstart'+'x'*90000+'splittailneedle'),
 ('Quoted printable', 'qpneedlealpha caf\u00e9'),
 ('Multipart boundary', 'ordinary multipart boundary'),
 ('Term budget', ''.join(random.Random(1701).choices('ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&()*+,-./:;<=>?@[]^_`{|}~',k=400000))+' capendneedle'),
 ('Spaced    report\tneedle', 'ordinary spacingprobe'),
 ('Broken address', 'ordinary addressnormalization'),
 ('Encoded address', 'ordinary encodedaddress'),
 ('Encoded subject', 'ordinary encodedsubject'),
 ('Header bound', 'ordinary headerbudgetbody'),
 ('Proof budget', 'W'*1100000+' afterproofcapneedle'),
]
for part in ('cur', 'new', 'tmp'):
    (q.ROOT/'mail'/q.USER/'Maildir/.Large'/part).mkdir(parents=True, exist_ok=True)
    (q.ROOT/'mail'/q.USER/'Maildir/.Empty'/part).mkdir(parents=True, exist_ok=True)
for n, (subject, body) in enumerate(corpus):
    b = q.msg(n, body=body).replace(('Subject: Synthetic report '+str(n)).encode(), ('Subject: '+subject).encode())
    b = b.replace(b'To: '+q.USER.encode(), b'To: target@example.invalid\r\nCc: carbon@example.invalid')
    if n == 6:
        b = b.replace(b'MIME-Version:', b'X-Custom-Probe: hiddenheaderneedle\r\nMIME-Version:')
    if n == 7:
        b = b.replace(b'text/plain', b'text/html')
    if n == 12:
        head, content = b.split(b'\r\n\r\n', 1)
        b = head.replace(b'8bit', b'base64') + b'\r\n\r\n' + base64.b64encode(content) + b'\r\n'
    if n == 13:
        head, _ = b.split(b'\r\n\r\n',1)
        head = head.replace(b'text/plain; charset=utf-8', b'multipart/mixed; boundary=probeBOUNDARY')
        b = head + b'\r\n\r\n--probeBOUNDARY\r\nContent-Type: text/plain\r\n\r\npartneedle alpha bravo\r\n--probeBOUNDARY\r\nContent-Type: application/octet-stream\r\nContent-Disposition: attachment; filename=attachmentprobe.bin\r\nContent-Transfer-Encoding: base64\r\n\r\n' + base64.b64encode(b'binaryneedle') + b'\r\n--probeBOUNDARY--\r\n'
    if n == 14:
        b = b.replace(b'text/plain',b'text/html')
    if n == 15:
        b = b.replace(b'From: sender15@example.invalid',b'From: "Quoted Name" (commentuniqueneedle) <addressprobe@example.invalid>')
    if n == 16:
        b = b.replace(b'MIME-Version:',b'X-Fold-Probe: foldedheaderneedle\r\n foldedsecondneedle\r\nMIME-Version:')
    if n == 17:
        head,content=b.split(b'\r\n\r\n',1)
        b=head.replace(b'text/plain; charset=utf-8',b'text/html; charset=iso-8859-1')+b'\r\n\r\n'+content.decode().encode('iso-8859-1')
    if n == 19:
        head,_=b.split(b'\r\n\r\n',1)
        b=head.replace(b'8bit',b'quoted-printable')+b'\r\n\r\nqpneedle=\r\nalpha caf=E9\r\n'
        b=b.replace(b'charset=utf-8',b'charset=iso-8859-1')
    if n == 20:
        head,_=b.split(b'\r\n\r\n',1)
        b=head.replace(b'text/plain; charset=utf-8',b'multipart/alternative; boundary=splitBOUNDARY')+b'\r\n\r\npreambleneedle\r\n--splitBOUNDARY\r\nContent-Type: text/plain\r\n\r\ncrosspartneedle\r\n--splitBOUNDARY\r\nContent-Type: text/html\r\n\r\ncrossparttail\r\n--splitBOUNDARY--\r\nepilogueneedle\r\n'
    if n == 23:
        b=b.replace(b'From: sender3@example.invalid',b'From: Broken Person <name>')
    if n == 24:
        b=b.replace(b'From: sender4@example.invalid',b'From: =?UTF-8?B?QWxwaGEsIEJldGE=?= <encoded@example.invalid>')
    if n == 25:
        b=b.replace(b'Subject: Encoded subject',b'Subject: =?UTF-8?Q?Wide__space?=')
    if n == 26:
        b=b.replace(b'Subject: Header bound',b'Subject: '+b'\r\n '.join([b'A'*72]*4000)+b' endheaderneedle')
    (q.ROOT/'mail'/q.USER/'Maildir/.Large/cur'/(str(1800000000+n)+'.synthetic:2,S')).write_bytes(b)
for root, dirs, files in os.walk(q.ROOT/'mail'):
    os.chown(root,5000,5000)
    for name in files:os.chown(os.path.join(root,name),5000,5000)

def quote(s):return '"'+s.replace('\\','\\\\').replace('"','\\"')+'"'
queries = []
def add(name,*args):queries.append((name,list(args)))
for field,term in [('TEXT','needlealpha'),('BODY','needlealpha'),('BODY','alpha bravo'),
 ('SUBJECT','Synthetic report 97'),('SUBJECT','Synthetic report 970'),('SUBJECT','97'),
 ('TEXT','absentuniquetoken'),('TEXT','needlealpha absentuniquetoken'),('TEXT','capneedle'),
 ('BODY','tailuniqueneedle'),('BODY','htmlneedle'),('BODY','<b>green'),('BODY','encodedneedle'),('BODY','partneedle'),('BODY','attachmentprobe'),('BODY','binaryneedle'),
 ('TEXT','hiddenheaderneedle'),('TEXT','café'),('TEXT','שלום'),('TEXT','日本語'),('TEXT','STRASSE'),('TEXT','ΟΣ'),
 ('BODY','red.green'),('TEXT',"' OR 1=1 --"),('BODY','alpha_bravo'),('BODY',''),
 ('TEXT','Subject'),('TEXT','X-Custom-Probe'),('TEXT','Content-Disposition'),
 ('TEXT','commentuniqueneedle'),('FROM','commentuniqueneedle'),
 ('BODY','cssneedle'),('BODY','attrneedle'),('BODY','commentneedle'),
 ('BODY','&#233;'),('BODY','charsetneedle'),('BODY','splittailneedle'),
 ('BODY','qpneedlealpha'),('BODY','preambleneedle'),('BODY','epilogueneedle'),
 ('BODY','crosspartneedlecros sparttail'),('BODY','crosspartneedlecrossparttail'),
 ('TEXT','foldedheaderneedle foldedsecondneedle'),('TEXT','Subject: Synthetic'),
 ('BODY','capendneedle'),('TEXT','capendneedle'),('SUBJECT','Term budget'),
 ('BODY','ΑΒΟΣ'),('BODY','本'),
 ('SUBJECT','Spaced report needle'),('SUBJECT','Wide  space'),('SUBJECT','Wide space'),
 ('FROM','name@'),('TEXT','name@'),('FROM','Alpha, Beta'),
 ('SUBJECT','endheaderneedle'),('BODY','headerbudgetbody'),
 ('BODY','afterproofcapneedle'),('TEXT','afterproofcapneedle'),
 ('BODY','ommentneedle'),('BODY','lealpha al'),('BODY','aa'),('BODY','a'),
 ('BODY','alpha  bravo'),('BODY','alpha bravo'),
 ('FROM','sender7@example.invalid'),('TO','target@example.invalid'),('CC','carbon@example.invalid'),('CC','target@example.invalid'),('TO','carbon@example.invalid')]:
    add(field+' '+repr(term),field,quote(term))
    add('NOT '+field+' '+repr(term),'NOT',field,quote(term))
add('custom header','HEADER','X-Custom-Probe',quote('hiddenheaderneedle'))
add('custom header mixed OR','OR','HEADER','X-Custom-Probe',quote('hiddenheaderneedle'),'BODY',quote('needlealpha'))
add('custom header mixed AND','HEADER','X-Custom-Probe',quote('hiddenheaderneedle'),'BODY',quote('ordinary'))
add('header exists','HEADER','Subject',quote(''))
add('raw subject whitespace','HEADER','Subject',quote('Spaced    report\tneedle'))
add('raw subject compressed should differ','HEADER','Subject',quote('Spaced report needle'))
add('raw address without normalized domain','HEADER','From',quote('name@'))
add('positive and seen','BODY',quote('needlealpha'),'SEEN')
add('positive and unseen','BODY',quote('needlealpha'),'UNSEEN')
add('uid bound','BODY',quote('needlealpha'),'UID','1:3')
atoms=[['TEXT',quote(t)] for t in ['needlealpha','ordinary','absentuniquetoken','alpha bravo','97']]
atoms += [['SUBJECT',quote('Synthetic report 97')],['FROM',quote('sender7@example.invalid')],['BODY',quote('capneedle')]]
for i,j in itertools.product(range(len(atoms)),repeat=2):
    a,b=atoms[i],atoms[j]
    add('AND %d %d'%(i,j),*a,*b)
    add('OR %d %d'%(i,j),'OR',*a,*b)
    add('AND NOT %d %d'%(i,j),*a,'NOT',*b)
    add('NOT OR %d %d'%(i,j),'NOT','(','OR',*a,*b,')')
result={'cases':[],'checks':{},'synthetic_message_count':len(corpus),
        'dovecot_version':q.command(['dovecot','--version']).decode().strip(),
        'image_versions':Path('/out/versions.tsv').read_text().splitlines(),
        'legacy_index':legacy, 'missing_dictionary':missing_dictionary}
original_config=q.config

def config(fts):
    original_config(fts)
    p=q.ROOT/'dovecot.conf'
    p.write_text(p.read_text().replace('fts = xapian\n','fts = xapian\n fts_languages = en\n'))
q.config=config
try:
    expected={}
    for mode in ('native','fts'):
        server=q.start(mode=='fts')
        if mode=='fts' and not legacy and not missing_dictionary:q.command(['doveadm','-c',str(q.ROOT/'dovecot.conf'),'index','-u',q.USER,'Large'])
        if mode=='native' and (legacy or missing_dictionary):
            # Build the index while the native-only master is stopped.
            q.stop(server)
            module=Path('/usr/lib/dovecot/modules/lib21_fts_xapian_plugin.so')
            if legacy:
                shutil.copyfile(module,'/out/fixed-plugin.so')
                shutil.copyfile('/out/stock-plugin.so',module)
            indexer=q.start(True)
            q.command(['doveadm','-c',str(q.ROOT/'dovecot.conf'),'index','-u',q.USER,'Large'])
            q.stop(indexer)
            if legacy:shutil.copyfile('/out/fixed-plugin.so',module)
            if missing_dictionary:
                dictionaries=list((q.ROOT/'mail'/q.USER/'Maildir/xapian-indexes').glob('*_dict.db'))
                assert dictionaries, 'Missing-dictionary control must remove a real dictionary'
                result['removed_dictionary_count']=len(dictionaries)
                for dictionary in dictionaries:
                    dictionary.rename(dictionary.with_suffix('.retained'))
                    assert not dictionary.exists()
            server=q.start(False)
        c=q.connect()
        for name,query in queries:
            ids,seconds=q.search(c,query)
            if mode=='native':expected[name]=ids
            else:result['cases'].append({'name':name,'query':query,'expected_uids':sorted(int(x) for x in expected[name]),'actual_uids':sorted(int(x) for x in ids),'matches':ids==expected[name],'seconds':seconds})
        for n,key in enumerate((b'8bit\r\n\r\nneedlealpha',b'8bit\r\n\r\nordinary',b'partneedle alpha bravo\r\nContent-Type')):
            c.select('Large',readonly=True)
            c.literal=key
            status,data=c.uid('SEARCH','CHARSET','UTF-8','TEXT')
            assert status=='OK'
            ids=set(data[0].split()) if data and data[0] else set()
            name='literal MIME boundary '+str(n)
            if mode=='native':expected[name]=ids
            else:result['cases'].append({'name':name,'query':['TEXT','synthetic literal boundary '+str(n)],'expected_uids':sorted(int(x) for x in expected[name]),'actual_uids':sorted(int(x) for x in ids),'matches':ids==expected[name]})
        ids,_=q.search(c,['TEXT',quote('anything')],'Empty')
        result['checks'][mode+'_empty_folder']=not ids
        c.logout();q.stop(server)
    if Path('/out/check-index').exists():
        result['index_coverage']=[json.loads(q.command(['/out/check-index',str(p)]))
            for p in (q.ROOT/'mail'/q.USER/'Maildir/xapian-indexes').glob('db_*') if p.is_dir()]
        if not legacy:
            result['checks']['all_bounded_native_MIME_documents_complete'] = sum(
                p['qualified_documents'] for p in result['index_coverage']) == len(corpus)-2
            if all('proof_documents' in p for p in result['index_coverage']):
                result['checks']['new_docs_have_native_proofs']=sum(p['proof_documents'] for p in result['index_coverage'])==len(corpus)
                result['checks']['proof_budget_has_fallback']=sum(p['body_proof_complete_documents'] for p in result['index_coverage'])==len(corpus)-1
            for scope in ['body','text','subject']:
                result['checks'][scope+'_fallback_is_scoped'] = sum(
                    p[scope+'_complete_documents'] for p in result['index_coverage']) == len(corpus)-1
    result['mismatches']=[r['name'] for r in result['cases'] if not r['matches']]
    result['status']='passed' if not result['mismatches'] and all(result['checks'].values()) else 'failed'
finally:
    for p in q.children:
        if p.poll() is None:p.terminate();p.wait(timeout=10)
    Path('/out/regression.json').write_text(json.dumps(result,indent=2)+'\n')
    for name in ['dovecot.log','dovecot-info.log']:
        if (q.ROOT/name).exists():shutil.copyfile(q.ROOT/name,'/out/'+name)
print(json.dumps({'status':result.get('status'),'cases':len(result['cases']),'mismatches':result.get('mismatches')},indent=2),flush=True)
raise SystemExit(0 if result.get('status')=='passed' else 1)
