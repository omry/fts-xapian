"""Offline compaction of only this synthetic fixture, after stopping its master."""
from pathlib import Path
import json,os,shutil,subprocess
import qualify as q

def compact(database):
    assert Path('/qualification-image').is_dir() and str(database).startswith('/fixture/')
    output=database.with_name(database.name+'.compacted')
    assert not output.exists()
    def mail_uid():
        os.setgroups([]);os.setgid(5000);os.setuid(5000)
    result=json.loads(subprocess.check_output(['/out/profile-index',str(database),str(output)],preexec_fn=mail_uid))
    old=database.with_name(database.name+'.before')
    database.rename(old);output.rename(database);shutil.rmtree(old)
    result['reopened_counts']=json.loads(q.command(['/out/check-index',str(database)]))
    return result
