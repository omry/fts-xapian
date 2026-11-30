#!/usr/bin/env python3
"""Disposable, disconnected synthetic Dovecot/FTS correctness and resource pilot."""
import datetime
import hashlib
import imaplib
import json
import os
from pathlib import Path
import random
import shutil
import socket
import subprocess
import threading
import time

TEST_MESSAGES = int(os.environ.get('XAPIAN_TEST_MESSAGES', '4000'))
assert 100 <= TEST_MESSAGES <= 4000
ROOT = Path('/fixture')
USER = 'probe@example.invalid'
OTHER = 'other@example.invalid'
RESULT = {'started_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
          'checks': [], 'measurements': {}, 'searches': [], 'phase': 'setup'}
children = []


def save():
    Path('/out/qualification.json').write_text(json.dumps(RESULT, indent=2) + '\n')


def command(args, timeout=90):
    p = subprocess.run(args, capture_output=True, timeout=timeout)
    if p.returncode:
        # All diagnostic files contain synthetic identities/data only.
        Path('/out/failed-command.log').write_bytes(p.stdout + p.stderr)
        raise RuntimeError('Synthetic command failed: ' + args[0])
    return p.stdout


def check(name, value=True):
    if not value:
        raise AssertionError(name)
    RESULT['checks'].append(name)
    print('PASS ' + name, flush=True)
    save()


def resources():
    rss = 0
    count = 0
    for p in Path('/proc').iterdir():
        if not p.name.isdigit():
            continue
        try:
            name = (p / 'comm').read_text().strip()
            if name in {'dovecot', 'imap', 'imap-login', 'auth', 'auth-worker',
                        'indexer', 'indexer-worker', 'doveadm', 'anvil', 'log', 'config'}:
                for line in (p / 'status').read_text().splitlines():
                    if line.startswith('VmRSS:'):
                        rss += int(line.split()[1]) * 1024
                        count += 1
        except (OSError, ValueError):
            pass
    cgroup = Path('/sys/fs/cgroup')
    stats = {}
    try:
        for l in (cgroup / 'memory.stat').read_text().splitlines():
            k, v = l.split()
            if k in {'anon', 'file', 'kernel'}:
                stats[k] = int(v)
        stats['total'] = int((cgroup / 'memory.current').read_text())
        stats['limit'] = (cgroup / 'memory.max').read_text().strip()
    except OSError:
        stats['unavailable'] = True
    return {'dovecot_aggregate_rss_bytes': rss, 'dovecot_process_count': count,
            'container_memory': stats}


class Meter:
    def __enter__(self):
        self.stop = threading.Event()
        self.samples = []
        def loop():
            while not self.stop.is_set():
                self.samples.append(resources())
                self.stop.wait(.05)
        self.thread = threading.Thread(target=loop, daemon=True)
        self.start = time.monotonic()
        self.thread.start()
        return self

    def __exit__(self, *args):
        self.stop.set()
        self.thread.join(timeout=2)
        self.elapsed = time.monotonic() - self.start

    def summary(self):
        return {'seconds': self.elapsed, 'samples': len(self.samples),
                'peak_dovecot_aggregate_rss_bytes': max((s['dovecot_aggregate_rss_bytes'] for s in self.samples), default=0),
                'peak_container_bytes': max((s['container_memory'].get('total', 0) for s in self.samples), default=0),
                'peak_container_anon_bytes': max((s['container_memory'].get('anon', 0) for s in self.samples), default=0),
                'peak_container_file_cache_bytes': max((s['container_memory'].get('file', 0) for s in self.samples), default=0)}


def config(fts):
    text = '''protocols = imap
listen = 127.0.0.1
base_dir = /fixture/run
state_dir = /fixture/state
log_path = /fixture/dovecot.log
info_log_path = /fixture/dovecot-info.log
ssl = no
disable_plaintext_auth = no
auth_mechanisms = plain
auth_failure_delay = 0
mail_location = maildir:~/Maildir
first_valid_uid = 5000
passdb {
 driver = static
 args = password=synthetic-only
}
userdb {
 driver = static
 args = uid=5000 gid=5000 home=/fixture/mail/%u allow_all_users=yes
}
namespace inbox {
 inbox = yes
 separator = .
}
service imap-login {
 inet_listener imap {
  address = 127.0.0.1
  port = 1143
 }
}
service indexer-worker {
 process_limit = 1
 vsz_limit = 2G
}
'''
    if fts:
        text += '''mail_plugins = fts fts_xapian
plugin {
 fts = xapian
 fts_xapian = partial=3 full=20 lowmemory=128 maxthreads=2 verbose=0
 fts_autoindex = no
 fts_enforced = yes
}
'''
    (ROOT / 'dovecot.conf').write_text(text)


def start(fts):
    config(fts)
    log = open('/out/fixture-master.log', 'ab')
    p = subprocess.Popen(['dovecot', '-F', '-c', str(ROOT / 'dovecot.conf')], stdout=log, stderr=log)
    log.close()
    children.append(p)
    for _ in range(100):
        if p.poll() is not None:
            raise RuntimeError('Synthetic Dovecot startup failed')
        try:
            with socket.create_connection(('127.0.0.1', 1143), timeout=.2):
                return p
        except OSError:
            time.sleep(.1)
    raise RuntimeError('Synthetic listener timeout')


def stop(p):
    p.terminate()
    p.wait(timeout=20)
    time.sleep(.2)


def connect(user=USER):
    c = imaplib.IMAP4('127.0.0.1', 1143, timeout=60)
    c.login(user, 'synthetic-only')
    return c


def search(c, query, folder='Large'):
    status, _ = c.select(folder, readonly=True)
    assert status == 'OK'
    start_time = time.monotonic()
    encoded = []
    for q in query:
        # IMAP atoms cannot contain UTF-8 octets; quote non-ASCII terms.
        if not q.isascii() and not q.startswith('"'):
            q = '"' + q.replace('\\', '\\\\').replace('"', '\\"') + '"'
        encoded.append(q.encode('utf-8'))
    status, data = c.uid('SEARCH', 'CHARSET', 'UTF-8', *encoded)
    elapsed = time.monotonic() - start_time
    assert status == 'OK', 'Synthetic search failure'
    ids = set(data[0].split()) if data and data[0] else set()
    return ids, elapsed


def msg(n, body=None):
    if body is None:
        rng = random.Random(n)
        words = ['project', 'meeting', 'document', 'review', 'budget', 'release', 'family', 'travel']
        words += ['token' + str(i) for i in range(512)]
        text = ' '.join(rng.choices(words, k=6500))
        markers = ' needlealpha invoice12345 café שלום עולם alpha bravo ' if n % 97 == 0 else ' ordinary message '
        body = text + markers
    return (f'From: sender{n % 20}@example.invalid\r\nTo: {USER}\r\n'
            f'Subject: Synthetic report {n}\r\nMessage-ID: <synthetic-{n}@example.invalid>\r\n'
            'MIME-Version: 1.0\r\nContent-Type: text/plain; charset=utf-8\r\n'
            'Content-Transfer-Encoding: 8bit\r\n\r\n' + body + '\r\n').encode()


def populate():
    command(['groupadd', '-g', '5000', 'fixturemail'])
    command(['useradd', '-u', '5000', '-g', '5000', '-M', '-s', '/usr/sbin/nologin', 'fixturemail'])
    bytes_total = 0
    for user in [USER, OTHER]:
        for box in ['', '.Large', '.Moved', '.OtherFolder']:
            for part in ['cur', 'new', 'tmp']:
                p = ROOT / 'mail' / user / 'Maildir' / box / part
                p.mkdir(parents=True, exist_ok=True)
        for n in range(TEST_MESSAGES if user == USER else 2):
            data = msg(n) if user == USER else msg(n, body='otheraccountsecret')
            p = ROOT / 'mail' / user / 'Maildir/.Large/cur' / (str(1800000000 + n) + '.synthetic:2,S')
            p.write_bytes(data)
            bytes_total += len(data)
    for base, dirs, files in os.walk(ROOT / 'mail'):
        os.chown(base, 5000, 5000)
        for f in files:
            os.chown(os.path.join(base, f), 5000, 5000)
    return bytes_total


def run():
    assert os.geteuid() == 0 and Path('/qualification-image').is_dir()
    assert sorted(p.name for p in Path('/sys/class/net').iterdir()) == ['lo']
    assert not ROOT.exists()
    ROOT.mkdir()
    RESULT['synthetic_message_bytes'] = populate()
    RESULT['synthetic_message_count'] = TEST_MESSAGES + 2
    RESULT['image_versions'] = Path('/out/versions.tsv').read_text().splitlines()
    RESULT['resource_limits'] = resources()['container_memory']
    baseline = start(False)
    c = connect()
    queries = [
        ('word', ['TEXT', 'needlealpha']),
        ('substring', ['TEXT', 'dlealp']),
        ('digits_substring', ['TEXT', 'voice123']),
        ('unicode_accent', ['TEXT', 'café']),
        ('unicode_hebrew', ['TEXT', 'שלום']),
        ('phrase', ['TEXT', '"alpha bravo"']),
        ('subject', ['SUBJECT', '"Synthetic report 97"']),
        ('from', ['FROM', 'sender7@example.invalid']),
        ('boolean_and', ['TEXT', 'needlealpha', 'FROM', 'sender7@example.invalid']),
        ('boolean_or', ['OR', 'TEXT', 'needlealpha', 'TEXT', 'no_such_term_zz']),
        ('boolean_not', ['NOT', 'TEXT', 'needlealpha']),
        ('absent', ['TEXT', 'no_such_term_zz']),
    ]
    expected = {}
    RESULT['phase'] = 'baseline_search'
    with Meter() as meter:
        for name, q in queries:
            ids, seconds = search(c, q)
            expected[name] = ids
            RESULT['searches'].append({'case': name, 'mode': 'baseline', 'matches': len(ids), 'seconds': seconds})
            print('BASELINE ' + name + ' ' + str(round(seconds, 3)) + 's', flush=True)
    RESULT['measurements']['baseline_search'] = meter.summary()
    c.logout()
    stop(baseline)
    indexed = start(True)
    RESULT['phase'] = 'initial_index'
    save()
    with Meter() as meter:
        command(['doveadm', '-c', str(ROOT / 'dovecot.conf'), 'index', '-u', USER, 'Large'], timeout=600)
    RESULT['measurements']['initial_index'] = meter.summary()
    check('exact u5 Dovecot loads newly built Xapian plugin and indexes synthetic corpus')
    c = connect()
    RESULT['phase'] = 'indexed_search'
    mismatches = []
    with Meter() as meter:
        for name, q in queries:
            ids, seconds = search(c, q)
            same = ids == expected[name]
            RESULT['searches'].append({'case': name, 'mode': 'indexed', 'matches': len(ids), 'seconds': seconds, 'same_uid_set_as_baseline': same})
            if not same:
                mismatches.append(name)
            print('INDEXED ' + name + ' ' + str(round(seconds, 3)) + 's same=' + str(same), flush=True)
    RESULT['measurements']['indexed_search'] = meter.summary()
    RESULT['semantic_mismatches'] = mismatches
    check('no other-account hits', search(c, ['TEXT', 'otheraccountsecret'])[0] == set())
    # Test new APPEND, update-on-search, copy isolation and exact UID EXPUNGE.
    c.select('Large', readonly=False)
    assert c.append('Large', None, None, msg(5001, body='newuniquemarker'))[0] == 'OK'
    new_ids, seconds = search(c, ['TEXT', 'newuniquemarker'])
    check('new appended message becomes searchable', len(new_ids) == 1)
    uid = next(iter(new_ids))
    c.select('Large', readonly=False)
    assert c.uid('COPY', uid, 'Moved')[0] == 'OK'
    check('copy indexed in destination folder', len(search(c, ['TEXT', 'newuniquemarker'], 'Moved')[0]) == 1)
    check('unrelated folder isolation', not search(c, ['TEXT', 'newuniquemarker'], 'OtherFolder')[0])
    c.select('Large', readonly=False)
    assert c.uid('STORE', uid, '+FLAGS.SILENT', '(\\Deleted)')[0] == 'OK'
    assert c.uid('EXPUNGE', uid)[0] == 'OK'
    check('expunged message absent from source search', not search(c, ['TEXT', 'newuniquemarker'])[0])
    check('copy remains after source expunge', len(search(c, ['TEXT', 'newuniquemarker'], 'Moved')[0]) == 1)
    c.logout()
    time.sleep(1)
    RESULT['measurements']['idle_fts'] = resources()
    RESULT['index_allocated_bytes'] = int(command(['du', '-s', '-B1', str(ROOT / 'mail' / USER / 'Maildir/xapian-indexes')]).split()[0])
    stop(indexed)
    check('all indexed query UID sets equal baseline', not mismatches)
    RESULT['status'] = 'passed'


def main():
    try:
        run()
    except BaseException as exc:
        RESULT['status'] = 'failed'
        RESULT['error_type'] = type(exc).__name__
        RESULT['error'] = str(exc)[:500]
        print('FAIL ' + type(exc).__name__ + ': ' + str(exc)[:500], flush=True)
    finally:
        for p in children:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait()
        for n in ['dovecot.log', 'dovecot-info.log']:
            if (ROOT / n).exists():
                shutil.copyfile(ROOT / n, '/out/' + n)
        RESULT['completed_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        RESULT['limits'] = 'Synthetic disconnected corpus only. RSS sum double-counts shared pages; cgroup includes fixture driver and file cache. No real-mail timing, attachment extraction, production changes or indexer concurrency capacity qualification.'
        save()
    raise SystemExit(0 if RESULT['status'] == 'passed' else 1)


if __name__ == "__main__":
    main()
