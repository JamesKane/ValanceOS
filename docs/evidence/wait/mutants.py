import subprocess, shutil, sys
# Run from the repository root. Each break of `vcore::wait` must fail a test, and
# breaks are put back whatever happens. A hang counts: the test had to stop it.
F='lib/vcore/src/wait.rs'
L='lib/vcore/src/session/link.rs'
src=open(F).read()
link=open(L).read()
M=[
("no rotation of sleepers","self.first = (i + 1) % n;","self.first = 0;"),
("told sleepers not woken","            for j in 0..k { sleepers[(self.first + j) % n].woke() }\n",""),
("timers not limited to the turn","                if let Some(key) = self.timers.take(self.turn) { return Some(Got::Timer(key)) }\n            }\n","                if let Some(key) = self.timers.take(self.turn) { self.due += 1; return Some(Got::Timer(key)) }\n            }\n"),
("sleep ignores timers","(Some(a), Some(b)) => Some(a.min(b)),\n                (a, b) => a.or(b),","(a, _) => a,"),
("leeway ignored in wake","self.list.iter().map(|e| e.latest).min()","self.list.iter().map(|e| e.at).min()"),
("timers fire early","if self.list.last()?.at > now.0 { return None }\n",""),
("no poll before sleeping","self.filled = self.set.wait(Some(Instant(0)), &mut self.batch);","self.filled = 0;"),
("notes not validated","if len > NOTE_BYTES || core::str::from_utf8(&out[..len]).is_err() { return Some(None) }","if len > NOTE_BYTES { return Some(None) }"),
("notes not armed before sleeping","if !self.arm_notes() { continue }\n",""),
# Not here: leaving the note flag set after waking. It costs a sender one needless
# raise and loses nothing, so no test of behaviour can see it.
("a full ring doesn't coalesce","if (0..unread).any(|i| { let n = waiting(i); n.len == b.len() as u32 && n.text == text }) { return Ok(Posted::Coalesced) }\n",""),
("a read note counts as unread","(0..unread).any(","(0..NOTE_CELLS).any("),
("reserved keys accepted","if key >= RESERVED { return Err(Refused::OutOfRange) }\n",""),
]
bad=0
try:
    for name,a,b in M:
        assert src.count(a)==1,name
        open(F,'w').write(src.replace(a,b))
        r=subprocess.run("timeout 45 cargo test -p vcore --test wait 2>&1",shell=True,capture_output=True,text=True)
        fails=[l.split()[1] for l in r.stdout.splitlines() if l.startswith('test ') and l.endswith('FAILED')]
        hung=r.returncode==124
        if 'could not compile' in r.stdout: print(f'{name:34} DID NOT COMPILE'); bad+=1; continue
        ok=r.returncode!=0
        if not ok: bad+=1
        print(f"{name:34} {'caught' if ok else 'NOT CAUGHT':11}{'hung, ' if hung else ''}{', '.join(fails)[:90]}")
finally:
    open(F,'w').write(src)
try:
    a="while let Some(call) = self.desk.try_recv()? {"
    assert link.count(a)==1
    open(L,'w').write(link.replace(a,"while let Some(call) = Some(self.desk.recv()?) {"))
    r=subprocess.run("timeout 45 cargo test -p vcore --test session a_client_dying 2>&1",shell=True,capture_output=True,text=True)
    if r.returncode==0 or 'could not compile' in r.stdout: bad+=1
    print(f"{'serve_desk blocks on a wake':34} {'caught' if r.returncode else 'NOT CAUGHT':11}{'hung' if r.returncode==124 else ''}")
finally:
    open(L,'w').write(link)
print('uncaught:',bad)
sys.exit(bad)
