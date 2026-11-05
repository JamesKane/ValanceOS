//! The part of the fake kernel that sessions need: Endpoints that carry
//! capabilities, WaitSets, shared memory and domain death. Real threads, one
//! lock, as the kernel has. It has no domains' address spaces, so read-only
//! mappings aren't enforced here: `attacks.sh` and the types cover that.
use std::{cell::Cell, collections::{HashMap, VecDeque}, sync::{Condvar, Mutex}, time::Duration, vec::Vec, boxed::Box};
use crate::{Carry, SleepArgs, WatchArgs, GIFTS};

pub const BASE: u64 = 1 << 20;
std::thread_local! { static DOMAIN: Cell<u64> = const { Cell::new(0) }; }
/// Which domain this thread is in.
pub fn sim_domain(d: u64) { DOMAIN.set(d) }

#[derive(Clone, Copy, PartialEq)]
enum Role { Signal, Raiser, Client, Server, Mint, Set, Memory, Reply(u64), Watch(u64) }
#[derive(Clone, Copy)]
struct Entry { obj: usize, role: Role, kind: u32, tag: u64, owner: u64, badge: u64 }
struct Member { set: usize, obj: usize, class: u32, key: u64, queued: bool }
#[derive(Default)]
struct Ep { clients: u32, serving: bool, noticed: bool, queue: VecDeque<u64> }
#[derive(Default)]
struct Set { capacity: usize, members: usize, ready: VecDeque<u64> }
enum State { Queued, Taken, Answered(Vec<u8>, Vec<u32>), Gone }
struct Call { state: State, req: Vec<u8>, gifts: Vec<u32>, from: u64, badge: u64 }
#[derive(Default)]
struct K {
    next: u64, slots: HashMap<u32, Entry>, eps: HashMap<usize, Ep>, sets: HashMap<usize, Set>,
    mem: HashMap<usize, usize>, members: HashMap<u64, Member>, calls: HashMap<u64, Call>, last_ep: usize,
}
static KERNEL: Mutex<Option<K>> = Mutex::new(None);
static CHANGED: Condvar = Condvar::new();

impl K {
    fn id(&mut self) -> u64 { self.next += 1; self.next }
    fn slot(&mut self, obj: usize, role: Role, kind: u32, tag: u64) -> u64 {
        let s = BASE + self.id();
        self.slots.insert(s as u32, Entry { obj, role, kind, tag, owner: DOMAIN.get(), badge: 0 });
        s
    }
    fn fire(&mut self, obj: usize, class: u32) {
        let ids: Vec<u64> = self.members.iter().filter(|(_, m)| m.obj == obj && m.class == class).map(|(i, _)| *i).collect();
        for i in ids {
            let m = self.members.get_mut(&i).unwrap();
            if m.queued { continue }
            m.queued = true;
            let set = m.set;
            self.sets.get_mut(&set).unwrap().ready.push_back(i);
        }
    }
    fn fail(&mut self, id: u64) { if let Some(c) = self.calls.get_mut(&id) { c.state = State::Gone } }
    fn close(&mut self, slot: u32) {
        let Some(e) = self.slots.remove(&slot) else { return };
        match e.role {
            Role::Client => {
                let ep = self.eps.get_mut(&e.obj).unwrap();
                ep.clients -= 1;
                if ep.clients == 0 && !ep.noticed { ep.noticed = true; self.fire(e.obj, 5) }
            }
            Role::Server => {
                let ep = self.eps.get_mut(&e.obj).unwrap();
                ep.serving = false;
                let q: Vec<u64> = ep.queue.drain(..).collect();
                for id in q { self.fail(id) }
                self.fire(e.obj, 7);
            }
            Role::Reply(id) => {
                if matches!(self.calls.get(&id).map(|c| &c.state), Some(State::Taken)) { self.fail(id) }
            }
            Role::Watch(i) => {
                if let Some(m) = self.members.remove(&i) {
                    let s = self.sets.get_mut(&m.set).unwrap();
                    s.ready.retain(|x| *x != i);
                    s.members -= 1;
                }
            }
            _ => {}
        }
    }
    fn die(&mut self, d: u64) {
        // A gift in flight is still in the caller's slot, so it goes with it.
        for ep in self.eps.values_mut() { let c = &self.calls; ep.queue.retain(|id| c.get(id).is_none_or(|x| x.from != d)); }
        self.calls.retain(|_, c| c.from != d);
        let mine: Vec<u32> = self.slots.iter().filter(|(_, e)| e.owner == d).map(|(s, _)| *s).collect();
        for s in mine { self.close(s) }
    }
    fn hand(&mut self, gifts: &[u32], c: &mut Carry) {
        c.n = gifts.len() as u32;
        for (i, g) in gifts.iter().enumerate().take(GIFTS) {
            let e = self.slots.get_mut(g).unwrap();
            e.owner = DOMAIN.get();
            (c.caps[i], c.kinds[i], c.tags[i]) = (*g, e.kind, e.tag);
        }
    }
}
fn bytes(c: &Carry) -> Vec<u8> { unsafe { core::slice::from_raw_parts(c.data as *const u8, c.len) }.to_vec() }
fn gifts(c: &Carry) -> Vec<u32> { c.caps[..c.n as usize].to_vec() }
fn fill(c: &Carry, b: &[u8]) { unsafe { core::ptr::copy_nonoverlapping(b.as_ptr(), c.data as *mut u8, b.len().min(c.len)) } }

/// The kernel's side of a domain's death: nothing of the domain's runs.
pub fn sim_kill(d: u64) {
    let mut g = KERNEL.lock().unwrap();
    g.get_or_insert_default().die(d);
    CHANGED.notify_all();
}

/// What `spawn` does with a boot Endpoint: it moves into the new domain.
pub fn sim_adopt(slot: u32) {
    let mut g = KERNEL.lock().unwrap();
    g.get_or_insert_default().slots.get_mut(&slot).unwrap().owner = DOMAIN.get();
}

pub fn handles(op: u64, a: u64) -> bool {
    matches!(op, 14 | 18 | 19 | 20 | 21 | 22 | 23 | 24) || (matches!(op, 1 | 2 | 11 | 12 | 17) && (a & 0xffff_ffff) >= BASE)
}

pub fn syscall(op: u64, a: u64, b: u64) -> u64 {
    let mut g = KERNEL.lock().unwrap();
    let k = g.get_or_insert_default();
    let slot = a as u32;
    let r = match op {
        1 => { k.close(slot); 0 }
        14 => {
            let (kind, id) = (a >> 32, k.id() as usize);
            match kind {
                0 => k.slot(id, Role::Signal, 0, 0),
                1 => {
                    k.eps.insert(id, Ep { clients: 1, serving: true, ..Default::default() });
                    k.last_ep = id;
                    k.slot(id, Role::Client, 3, b)
                }
                2 => { let e = k.last_ep; k.slot(e, Role::Server, 0, b) }
                3 => { k.sets.insert(id, Set { capacity: b as usize, ..Default::default() }); k.slot(id, Role::Set, 0, 0) }
                4 => {
                    let m: &'static mut [u32] = Box::leak(std::vec![0u32; b as usize].into_boxed_slice());
                    k.mem.insert(id, m.as_mut_ptr() as usize);
                    k.slot(id, Role::Memory, 2, 2 << 4 | b << 8)
                }
                _ => 0,
            }
        }
        11 => { let e = k.slots[&slot]; k.slot(e.obj, Role::Memory, 2, e.tag | 1) }
        12 => { let e = k.slots[&slot]; k.mem[&e.obj] as u64 }
        17 => {
            let e = k.slots[&slot];
            k.fire(e.obj, 1);
            1
        }
        22 => { let e = k.slots[&slot]; k.slot(e.obj, Role::Raiser, 4, 0) }
        23 => {
            let e = k.slots[&slot];
            let s = k.slot(e.obj, Role::Client, 3, e.tag);
            k.slots.get_mut(&(s as u32)).unwrap().badge = b;
            let ep = k.eps.get_mut(&e.obj).unwrap();
            ep.clients += 1;
            ep.noticed = false;
            s
        }
        24 => { let e = k.slots[&slot]; k.slot(e.obj, Role::Mint, 5, e.tag) }
        20 => {
            let w = unsafe { &*(a as *const WatchArgs) };
            let (set, src) = (k.slots[&w.set].obj, k.slots[&w.source]);
            let s = k.sets.get_mut(&set).unwrap();
            if s.members == s.capacity { 0 } else {
                s.members += 1;
                let i = k.id();
                k.members.insert(i, Member { set, obj: src.obj, class: w.class, key: w.key, queued: false });
                let (noticed, waiting) = k.eps.get(&src.obj).map_or((false, false), |e| (e.noticed, !e.queue.is_empty()));
                if w.class == 5 && noticed { k.fire(src.obj, 5) }
                if w.class == 3 && waiting { k.fire(src.obj, 3) }
                if w.class == 7 && !k.eps[&src.obj].serving { k.fire(src.obj, 7) }
                k.slot(0, Role::Watch(i), 0, 0)
            }
        }
        21 => {
            let args = unsafe { &*(b as *const SleepArgs) };
            let set = k.slots[&slot].obj;
            loop {
                let k = g.as_mut().unwrap();
                let s = k.sets.get_mut(&set).unwrap();
                let got: Vec<u64> = (0..args.n).map_while(|_| s.ready.pop_front()).collect();
                if !got.is_empty() {
                    for (i, id) in got.iter().enumerate() {
                        let m = k.members.get_mut(id).unwrap();
                        m.queued = false;
                        unsafe { *(args.out as *mut [u64; 2]).add(i) = [m.key, m.class as u64] };
                    }
                    return got.len() as u64;
                }
                let now = super::ticks();
                if now >= args.until { return 0 }
                let (n, _) = CHANGED.wait_timeout(g, Duration::from_nanos((args.until - now).min(50_000_000))).unwrap();
                g = n;
            }
        }
        2 => {
            let pair = unsafe { &*(b as *const [usize; 2]) };
            let (out, back) = unsafe { (&*(pair[0] as *const Carry), &mut *(pair[1] as *mut Carry)) };
            let e = k.slots[&slot];
            if !k.eps[&e.obj].serving { return 0 }
            let id = k.id();
            k.calls.insert(id, Call { state: State::Queued, req: bytes(out), gifts: gifts(out), from: DOMAIN.get(), badge: e.badge });
            k.eps.get_mut(&e.obj).unwrap().queue.push_back(id);
            k.fire(e.obj, 3);
            CHANGED.notify_all();
            loop {
                let k = g.as_mut().unwrap();
                match k.calls.get(&id).map(|c| &c.state) {
                    Some(State::Answered(..)) => {
                        let Some(Call { state: State::Answered(rep, got), .. }) = k.calls.remove(&id) else { unreachable!() };
                        fill(back, &rep);
                        k.hand(&got, back);
                        return 1;
                    }
                    Some(State::Gone) | None => { k.calls.remove(&id); return 0 }
                    _ => {}
                }
                g = CHANGED.wait(g).unwrap();
            }
        }
        18 => {
            let c = unsafe { &mut *(b as *mut Carry) };
            let obj = k.slots[&slot].obj;
            loop {
                let k = g.as_mut().unwrap();
                if !k.eps[&obj].serving { return 0 }
                if let Some(id) = k.eps.get_mut(&obj).unwrap().queue.pop_front() {
                    let call = k.calls.get_mut(&id).unwrap();
                    call.state = State::Taken;
                    let (req, gs, badge) = (call.req.clone(), core::mem::take(&mut call.gifts), call.badge);
                    fill(c, &req);
                    c.badge = badge;
                    k.hand(&gs, c);
                    c.reply = k.slot(0, Role::Reply(id), 0, 0) as u32;
                    return 1;
                }
                if a >> 32 != 0 { return 3 }
                g = CHANGED.wait(g).unwrap();
            }
        }
        19 => {
            let c = unsafe { &*(b as *const Carry) };
            let Role::Reply(id) = k.slots.remove(&slot).unwrap().role else { return 0 };
            match k.calls.get_mut(&id) {
                Some(call) => {
                    // The gift moves now, into the slot the call set aside, as
                    // `lease::ipc` has it: the server may die before the caller runs.
                    let (from, given) = (call.from, gifts(c));
                    call.state = State::Answered(bytes(c), given.clone());
                    for g in &given { k.slots.get_mut(g).unwrap().owner = from }
                    1
                }
                None => 0,
            }
        }
        _ => 1,
    };
    CHANGED.notify_all();
    r
}
