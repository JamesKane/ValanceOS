//! machc: machine descriptions in, checked Rust and reports out.
//!
//!     machc <machine-dir> <out-dir>     generate every chip
//!     machc --check <file> <machine-dir>  check one chip, print its errors
//!
//! A description is lines, and blocks in braces. `rust { ... }` is verbatim:
//! it is what the language can't yet say, and it is counted in the report.
use std::collections::{BTreeMap, BTreeSet};
use std::fmt::Write as _;
use std::{env, fs, path::Path, process};

// ---- Reading ---------------------------------------------------------------

#[derive(Clone, Debug)]
struct Node { head: Vec<String>, line: usize, kids: Vec<Node>, raw: Vec<String> }

fn parse(text: &str) -> Vec<Node> {
    let lines: Vec<&str> = text.lines().collect();
    let mut i = 0;
    block(&lines, &mut i)
}
fn block(lines: &[&str], i: &mut usize) -> Vec<Node> {
    let mut out = vec![];
    while *i < lines.len() {
        let raw = lines[*i];
        let line = *i + 1;
        *i += 1;
        let t = raw.split(" #").next().unwrap().trim();
        if t.is_empty() || t.starts_with('#') { continue }
        if t == "}" { return out }
        if t == "rust {" {
            let indent = raw.len() - raw.trim_start().len();
            let mut body = vec![];
            while *i < lines.len() {
                let l = lines[*i];
                *i += 1;
                if l.trim() == "}" && l.len() - l.trim_start().len() == indent { break }
                body.push(l.strip_prefix(&" ".repeat(indent + 2)).unwrap_or(l).to_string());
            }
            out.push(Node { head: vec!["rust".into()], line, kids: vec![], raw: body });
            continue;
        }
        let (open, t) = match t.strip_suffix('{') { Some(x) => (true, x.trim()), None => (false, t) };
        let head: Vec<String> = t.split_whitespace().map(String::from).collect();
        let kids = if open { block(lines, i) } else { vec![] };
        out.push(Node { head, line, kids, raw: vec![] });
    }
    out
}

/// `for n in 0..5 { ... }`, with `{n}` replaced in every token.
fn expand(nodes: Vec<Node>) -> Vec<Node> {
    let mut out = vec![];
    for n in nodes {
        if n.head.first().map(String::as_str) == Some("for") {
            let var = format!("{{{}}}", n.head[1]);
            let (a, b) = n.head[3].split_once("..").unwrap();
            for v in a.parse::<u64>().unwrap()..b.parse::<u64>().unwrap() {
                let mut kids = n.kids.clone();
                subst(&mut kids, &var, &v.to_string());
                out.extend(expand(kids));
            }
        } else {
            out.push(Node { kids: expand(n.kids), ..n });
        }
    }
    out
}
fn subst(nodes: &mut [Node], var: &str, val: &str) {
    for n in nodes {
        for h in &mut n.head { *h = h.replace(var, val) }
        subst(&mut n.kids, var, val);
    }
}

/// Integers: `|`, then `<<`, then `+`, then `*`. Spaces aren't allowed.
fn num(s: &str) -> Result<u64, String> {
    if let Some((a, b)) = s.rsplit_once('|') { return Ok(num(a)? | num(b)?) }
    if let Some((a, b)) = s.rsplit_once("<<") { return Ok(num(a)? << num(b)?) }
    if let Some((a, b)) = s.rsplit_once('+') { return Ok(num(a)? + num(b)?) }
    if let Some((a, b)) = s.rsplit_once('*') { return Ok(num(a)? * num(b)?) }
    let t = s.replace('_', "");
    match t.strip_prefix("0x") {
        Some(h) => u64::from_str_radix(h, 16),
        None => t.parse(),
    }.map_err(|_| format!("not a number: {s}"))
}

// ---- The model -------------------------------------------------------------

#[derive(Default, Clone)]
struct Class {
    name: String, regs_name: String, opaque: bool,
    regs: Vec<(String, u64, String, Option<String>)>,
    /// Name, lowest bit, highest bit. A field of one bit reads as a `bool`.
    bits: Vec<(String, Vec<(String, u64, u64)>)>,
    values: Vec<(String, Vec<(String, u64)>)>,
    quiets: Vec<(String, String, Vec<(String, String, String)>)>,
    params: Option<(String, Vec<(String, String)>)>,
    lifecycle: Option<Node>,
}

#[derive(Default, Clone)]
struct Instance {
    name: String, line: usize, class: Option<String>, ty: Option<String>,
    base: u64, size: u64, needs: Vec<String>, domain: Option<String>,
    master: Option<String>, via: Option<String>, tables: String,
    translator: bool, group: bool, sees: Vec<String>, observed: Option<String>, snoops: bool,
    within: Option<String>, addr_or: Option<u64>, params: Vec<(String, String)>,
    id: u32, va: u64, source: Option<String>,
    /// `None` until stated. Empty is stated: `lines none`.
    lines: Option<Vec<u64>>, lines_unknown: bool, streams: Vec<u64>,
}

#[derive(Default)]
struct Supply { name: String, line: usize, kind: String, by: Option<String>, under: Vec<String>, through: Vec<String>, root: bool, note: String }

#[derive(Default)]
struct Chip {
    name: String, isa: String, id_base: u32, parents_limit: usize,
    blocks: Vec<(String, u64, u64)>, nests: Vec<(String, String, String)>,
    supplies: Vec<Supply>, instances: Vec<Instance>, classes: Vec<Class>,
    wires: Vec<(String, Vec<String>)>, protocols: Vec<Vec<String>>,
    sequences: Vec<Node>, domains: Vec<Node>,
    reexports: Vec<String>, glue: Vec<String>,
    idle: Vec<Vec<String>>, lines_critical: Vec<String>, timers: Vec<Vec<String>>,
    complete: bool, unclaimed: Vec<(String, String)>,
}

fn class_of(n: &Node) -> Class {
    let mut c = Class { name: n.head[1].clone(), ..Default::default() };
    if n.head.get(2).map(String::as_str) == Some("opaque") { c.opaque = true; c.regs_name = n.head[3].clone(); return c }
    c.regs_name = n.head.get(3).cloned().unwrap_or_default();
    for k in &n.kids {
        match k.head[0].as_str() {
            "reg" => c.regs.push((k.head[1].clone(), num(&k.head[2]).unwrap(), k.head[3].clone(), k.head.get(4).cloned())),
            "bits" => c.bits.push((k.head[1].clone(), k.head[2..].iter().map(|x| {
                let (a, b) = x.split_once(':').unwrap();
                match b.split_once("..") {
                    Some((lo, hi)) => (a.to_string(), num(lo).unwrap(), num(hi).unwrap()),
                    None => (a.to_string(), num(b).unwrap(), num(b).unwrap()),
                }
            }).collect())),
            "values" => c.values.push((k.head[1].clone(), k.kids.iter().map(|v| (v.head[0].clone(), num(&v.head[1]).unwrap())).collect())),
            "quiet" => c.quiets.push((k.head[1].clone(), k.head[2].clone(), k.kids.iter().map(|v| {
                (v.head[0].clone(), v.head[1].clone(), v.head.get(2).cloned().unwrap_or_default())
            }).collect())),
            "params" => c.params = Some((k.head[1].clone(), k.head[2..].iter().map(|x| {
                let (a, b) = x.split_once(':').unwrap(); (a.to_string(), b.to_string())
            }).collect())),
            "lifecycle" => c.lifecycle = Some(k.clone()),
            o => panic!("line {}: unknown in class: {o}", k.line),
        }
    }
    c
}

fn read_chip(nodes: &[Node], maps: &Path) -> Chip {
    let top = nodes.iter().find(|n| n.head[0] == "machine").expect("no machine block");
    let mut c = Chip { name: top.head[1].clone(), parents_limit: 8, ..Default::default() };
    if let Ok(t) = fs::read_to_string(maps.join(format!("{}.map", c.name))) {
        for l in t.lines() {
            let f: Vec<&str> = l.split_whitespace().collect();
            c.blocks.push((f[0].into(), num(f[1]).unwrap(), num(f[2]).unwrap()));
        }
    }
    for k in &top.kids {
        let h = &k.head;
        match h[0].as_str() {
            "isa" => c.isa = h[1].clone(),
            "ids" => c.id_base = num(&h[1]).unwrap() as u32,
            "limit" => c.parents_limit = num(&h[2]).unwrap() as usize,
            "block" => c.blocks.push((h[1].clone(), num(&h[2]).unwrap(), num(&h[3]).unwrap())),
            "nests" => c.nests.push((h[1].clone(), h[2].clone(), h[3..].join(" "))),
            "coverage" => c.complete = h[1] == "complete",
            "unclaimed" => c.unclaimed.push((h[1].clone(), h[2..].join(" "))),
            "supply" => {
                let mut s = Supply { name: h[1].clone(), line: k.line, kind: h[2].clone(), ..Default::default() };
                let mut i = 3;
                while i < h.len() {
                    match h[i].as_str() {
                        "root" => { s.root = true; i += 1 }
                        "by" => { s.by = Some(h[i + 1].clone()); i += 2 }
                        "under" => { s.under.push(h[i + 1].clone()); i += 2 }
                        "through" => { s.through.push(h[i + 1].clone()); i += 2 }
                        "note" => { s.note = h[i + 1..].join(" "); i = h.len() }
                        o => panic!("line {}: unknown in supply: {o}", k.line),
                    }
                }
                c.supplies.push(s);
            }
            "instance" => {
                let mut x = Instance { name: h[1].clone(), line: k.line, tables: "kernel".into(), ..Default::default() };
                let mut i = 2;
                while i < h.len() {
                    match h[i].as_str() {
                        "class" => x.class = Some(h[i + 1].clone()),
                        "type" => x.ty = Some(h[i + 1].clone()),
                        o => panic!("line {}: unknown in instance: {o}", k.line),
                    }
                    i += 2;
                }
                for a in &k.kids {
                    let f = &a.head;
                    match f[0].as_str() {
                        "regs" => { x.base = num(&f[1]).unwrap(); x.size = num(&f[2]).unwrap() }
                        "needs" => x.needs.extend(f[1..].iter().cloned()),
                        "domain" => x.domain = Some(f[1].clone()),
                        "master" => {
                            x.master = Some(f[1].clone());
                            let mut i = 2;
                            while i < f.len() {
                                match f[i].as_str() {
                                    "via" => x.via = Some(f[i + 1].clone()),
                                    "tables" => x.tables = f[i + 1].clone(),
                                    o => panic!("line {}: unknown in master: {o}", a.line),
                                }
                                i += 2;
                            }
                        }
                        "translator" => x.translator = true,
                        "group" => x.group = true,
                        "sees" => {
                            let at = f.iter().position(|t| t == "observed");
                            x.sees = f[1..at.unwrap_or(f.len())].to_vec();
                            x.observed = at.map(|p| f[p + 1..].join(" "));
                        }
                        "snoops" => x.snoops = true,
                        "within" => x.within = Some(f[1].clone()),
                        "addr-or" => x.addr_or = Some(num(&f[1]).unwrap()),
                        "param" => x.params.push((f[1].clone(), f[2].clone())),
                        "source" => x.source = Some(f[1..].join(" ")),
                        "lines" => match f[1].as_str() {
                            "none" => x.lines = Some(vec![]),
                            "unknown" => { x.lines = Some(vec![]); x.lines_unknown = true }
                            _ => x.lines = Some(f[1..].iter().map(|n| num(n).unwrap()).collect()),
                        },
                        "streams" => x.streams = f[1..].iter().map(|n| num(n).unwrap()).collect(),
                        o => panic!("line {}: unknown in instance: {o}", a.line),
                    }
                }
                c.instances.push(x);
            }
            "class" => c.classes.push(class_of(k)),
            "wire" => c.wires.push((h[1].clone(), h[2..].to_vec())),
            "protocol" => c.protocols.push(h[1..].to_vec()),
            "sequence" => c.sequences.push(k.clone()),
            "domain" => c.domains.push(k.clone()),
            "reexport" => c.reexports.push(h[1].clone()),
            "rust" => c.glue.extend(k.raw.iter().cloned()),
            "idle" => c.idle.push(h[1..].to_vec()),
            "timer" => c.timers.push(h[1..].to_vec()),
            "critical" => c.lines_critical.push(h[1..].join(" ")),
            o => panic!("line {}: unknown: {o}", k.line),
        }
    }
    c
}

// ---- Facts derived from a chip ---------------------------------------------

impl Chip {
    fn inst(&self, n: &str) -> Option<&Instance> { self.instances.iter().find(|i| i.name == n) }
    fn by_ty(&self, t: &str) -> Option<&Instance> { self.instances.iter().find(|i| i.ty.as_deref() == Some(t)) }
    /// Never stated, always worked out: rule 9 describes the running system.
    fn confined(&self, x: &Instance) -> bool {
        x.master.as_deref() == Some("through") && x.tables == "kernel"
            && x.via.as_ref().and_then(|v| self.inst(v)).is_some_and(|t| t.translator)
    }
    /// Everything a dependent of `x` needs: its supplies and its translator's.
    fn all_needs(&self, x: &Instance) -> BTreeSet<String> {
        let mut s: BTreeSet<String> = x.needs.iter().cloned().collect();
        if let Some(t) = x.via.as_ref().and_then(|v| self.inst(v)) { s.extend(t.needs.iter().cloned()) }
        s
    }
    fn supply(&self, n: &str) -> Option<&Supply> { self.supplies.iter().find(|s| s.name == n) }
    /// The instance whose window holds all of this block.
    fn claim(&self, b: &(String, u64, u64)) -> Option<&Instance> {
        self.instances.iter().find(|i| i.size > 0 && i.base <= b.1 && b.1 + b.2 <= i.base + i.size)
    }
}

// ---- Checks ----------------------------------------------------------------

const PAGE: u64 = 4096;

/// Making anything walks a domain's ancestors, so the tree's depth is a cost.
const MAX_DEPTH: usize = 8;
fn parent_of(d: &Node) -> Option<&str> {
    (d.head.get(4).map(String::as_str) == Some("under")).then(|| d.head[5].as_str())
}

/// Every endpoint answered by one domain, and no calls that wait on themselves.
fn check_calls(c: &Chip, e: &mut Vec<String>) {
    let holders = |kind: &str, p: &str| -> Vec<String> {
        c.domains.iter().filter(|d| d.kids.iter().any(|g| g.head.get(1).map(String::as_str) == Some(kind) && g.head.get(2).map(String::as_str) == Some(p)))
            .map(|d| d.head[1].clone()).collect()
    };
    let mut calls: BTreeMap<String, BTreeSet<String>> = BTreeMap::new();
    for p in endpoint_names(c) {
        let (servers, clients) = (holders("server", &p), holders("endpoint", &p));
        match servers.as_slice() {
            [] => e.push(format!("endpoint {p} has no server")),
            [s] => {
                if clients.is_empty() { e.push(format!("endpoint {p} has no client")) }
                for k in &clients {
                    if k == s { e.push(format!("{k} would call itself through {p}")) }
                    calls.entry(k.clone()).or_default().insert(s.clone());
                }
            }
            many => e.push(format!("endpoint {p} has two servers: {}", many.join(" and "))),
        }
    }
    // A call blocks, so calls that go round wait for each other for ever.
    for start in calls.keys() {
        let (mut seen, mut todo): (BTreeSet<&String>, Vec<&String>) = (BTreeSet::new(), calls[start].iter().collect());
        while let Some(d) = todo.pop() {
            if d == start && !calls[start].contains(start) { e.push(format!("calls go round through {start}")); break }
            if seen.insert(d) { if let Some(n) = calls.get(d) { todo.extend(n.iter()) } }
        }
    }
    // One holder for each function, because a Trap is authority over firmware.
    let mut functions = BTreeSet::new();
    for d in &c.domains {
        for g in d.kids.iter().filter(|g| g.head.get(1).map(String::as_str) == Some("trap")) {
            if !functions.insert(g.head[2].clone()) { e.push(format!("trap {} is held twice", g.head[2])) }
        }
    }
}

fn check(c: &Chip, classes: &[Class]) -> Vec<String> {
    let mut e = vec![];
    let class = |n: &str| classes.iter().chain(c.classes.iter()).find(|k| k.name == n);

    // Every block, the instances included. Identical ranges are one hardware
    // block with alternative personalities, as a Qualcomm serial engine is.
    let mut all: Vec<(String, u64, u64)> = c.blocks.clone();
    for i in &c.instances {
        if i.size > 0 && i.within.is_none() { all.push((i.name.clone(), i.base, i.size)) }
    }
    all.sort_by_key(|b| (b.1, b.2));
    let nested = |a: &str, b: &str| c.nests.iter().any(|(x, y, _)| (x == a && y == b) || (x == b && y == a));
    // A group owns all that's in it, whatever the map says is there.
    let inside = |a: &(String, u64, u64), b: &(String, u64, u64)| {
        c.inst(&a.0).is_some_and(|i| i.group) && b.1 >= a.1 && b.1 + b.2 <= a.1 + a.2
    };
    for (i, a) in all.iter().enumerate() {
        for b in &all[i + 1..] {
            if b.1 >= a.1 + a.2 { break }
            if (a.1, a.2) == (b.1, b.2) || nested(&a.0, &b.0) || inside(a, b) || inside(b, a) { continue }
            e.push(format!("windows overlap: {} and {}", a.0, b.0));
        }
    }

    // On a chip that says it's complete, nothing is forgotten: every block is
    // someone's, or says why not. A window with no source is how fiction gets in.
    if c.complete {
        for b in &c.blocks {
            if c.claim(b).is_none() && !c.unclaimed.iter().any(|u| u.0 == b.0) { e.push(format!("block {} isn't claimed", b.0)) }
        }
        for (n, why) in &c.unclaimed {
            match c.blocks.iter().find(|b| &b.0 == n) {
                None => e.push(format!("unclaimed {n}: no such block")),
                Some(b) => if let Some(i) = c.claim(b) { e.push(format!("unclaimed {n}: {} claims it", i.name)) }
            }
            if why.is_empty() { e.push(format!("unclaimed {n}: no reason")) }
        }
        for i in c.instances.iter().filter(|i| i.size > 0) {
            if i.source.is_none() { e.push(format!("instance {} has no source", i.name)) }
            if i.lines.is_none() { e.push(format!("instance {} doesn't say its lines", i.name)) }
        }
        // What the kernel builds has to be stated in full.
        for i in &c.instances {
            if let Some(d) = &i.domain { if !c.domains.iter().any(|k| &k.head[1] == d) { e.push(format!("instance {}: no domain {d}", i.name)) } }
        }
        for d in &c.domains {
            let budget = d.kids.iter().find(|k| k.head[0] == "budget");
            if budget.is_none() { e.push(format!("domain {} has no budget", d.head[1])) }
            if !d.kids.iter().any(|k| k.head[0] == "image") { e.push(format!("domain {} has no image", d.head[1])) }
            let spends = budget.is_some_and(|b| num(&b.head[1]).unwrap() > 0);
            if spends && !d.kids.iter().any(|k| k.head.get(1).map(String::as_str) == Some("own")) { e.push(format!("domain {} has a budget and no Own", d.head[1])) }
        }
        check_calls(c, &mut e);
    }

    // A line has one owner, and a stream one Master on its translator.
    let mut lines: BTreeMap<u64, &str> = BTreeMap::new();
    for i in &c.instances {
        for l in i.lines.iter().flatten() {
            if let Some(o) = lines.insert(*l, &i.name) { e.push(format!("line {l}: {o} and {}", i.name)) }
        }
    }
    let mut streams: BTreeMap<(&str, u64), &str> = BTreeMap::new();
    for i in &c.instances {
        if !i.streams.is_empty() && i.master.as_deref() != Some("through") { e.push(format!("instance {}: streams, but not through a translator", i.name)) }
        for s in &i.streams {
            if let Some(o) = streams.insert((i.via.as_deref().unwrap_or(""), *s), &i.name) { e.push(format!("stream {s}: {o} and {}", i.name)) }
        }
    }

    // A page can't be split: everything in it lives in one domain.
    let mut pages: BTreeMap<u64, Vec<&Instance>> = BTreeMap::new();
    for i in c.instances.iter().filter(|i| i.size > 0 && i.domain.is_some()) {
        for p in i.base / PAGE..=(i.base + i.size - 1) / PAGE { pages.entry(p).or_default().push(i) }
    }
    for (p, v) in &pages {
        let d: BTreeSet<_> = v.iter().map(|i| i.domain.clone().unwrap()).collect();
        if d.len() > 1 {
            let names: Vec<_> = v.iter().map(|i| i.name.as_str()).collect();
            e.push(format!("page {:#x} is split across domains: {}", p * PAGE, names.join(", ")));
        }
    }

    for i in &c.instances {
        let at = format!("line {}: {}", i.line, i.name);
        if let Some(cn) = &i.class {
            match class(cn) {
                None => e.push(format!("{at}: no class {cn}")),
                Some(k) => {
                    for (r, off, ..) in &k.regs {
                        if off + 4 > i.size { e.push(format!("{at}: register {r} at {off:#x} is outside the window")) }
                    }
                    let unconfined = i.master.is_some() && !c.confined(i);
                    if unconfined && !i.sees.is_empty() && k.quiets.is_empty() {
                        e.push(format!("{at}: an unconfined Master whose class has no quiet proof could never give memory back"));
                    }
                    if let Some((t, ps)) = &k.params {
                        for (p, _) in ps {
                            if !i.params.iter().any(|(n, _)| n == p) { e.push(format!("{at}: {t} needs param {p}")) }
                        }
                    }
                }
            }
        }
        for n in &i.needs {
            if c.supply(n).is_none() { e.push(format!("{at}: no supply {n}")) }
        }
        if (!i.sees.is_empty() || i.snoops) && i.observed.is_none() {
            e.push(format!("{at}: coherence with no source: say what it was observed from (rule 11)"));
        }
        if i.master.as_deref() == Some("through") || i.master.as_deref() == Some("bypass") {
            match i.via.as_ref().map(|v| (v, c.inst(v))) {
                None => e.push(format!("{at}: a Master through nothing")),
                Some((v, None)) => e.push(format!("{at}: no translator {v}")),
                Some((v, Some(t))) => {
                    if !t.translator { e.push(format!("{at}: {v} isn't a translator")) }
                    if t.needs.is_empty() { e.push(format!("{at}: translator {v} states no supply")) }
                }
            }
        }
        let degree = c.all_needs(i).len();
        if degree > c.parents_limit { e.push(format!("{at}: {degree} supplies, over the limit of {}", c.parents_limit)) }
        if let Some(g) = &i.within {
            match c.inst(g) {
                None => e.push(format!("{at}: no group {g}")),
                Some(p) => {
                    if i.base < p.base || i.base + i.size > p.base + p.size { e.push(format!("{at}: outside its group {g}")) }
                    if i.domain != p.domain { e.push(format!("{at}: not in its group's domain")) }
                }
            }
        }
    }

    // Every chain of supplies ends at a root, and none loops. A supply also
    // depends on whatever its provider reaches it through.
    let edges = |s: &Supply| -> Vec<String> {
        let mut v = s.under.clone();
        for t in &s.through {
            if let Some(i) = c.inst(t) { v.extend(i.needs.iter().cloned()) }
        }
        v
    };
    for s in &c.supplies {
        for t in &s.through {
            if c.inst(t).is_none() { e.push(format!("line {}: {} goes through nothing called {t}", s.line, s.name)) }
        }
        for u in &s.under {
            if c.supply(u).is_none() { e.push(format!("line {}: {}: no supply {u}", s.line, s.name)) }
        }
        if !s.root && s.by.is_none() { e.push(format!("line {}: {} has no provider and isn't a root", s.line, s.name)) }
        if !s.root && edges(s).is_empty() { e.push(format!("line {}: {} rests on nothing: no root reaches it", s.line, s.name)) }
        fn walk<'a>(c: &'a Chip, n: &'a str, path: &mut Vec<&'a str>, edges: &dyn Fn(&Supply) -> Vec<String>, e: &mut Vec<String>) {
            if path.contains(&n) {
                let m = format!("supply cycle: {} -> {n}", path.join(" -> "));
                if !e.contains(&m) && path[0] == n { e.push(m) }
                return;
            }
            let Some(s) = c.supply(n) else { return };
            path.push(&s.name);
            for x in edges(s) {
                let Some(t) = c.supply(&x) else { continue };
                walk(c, &t.name, path, edges, e);
            }
            path.pop();
        }
        walk(c, &s.name, &mut vec![], &edges, &mut e);
    }

    // Incident 10: a timer that stops in an idle state needs one that doesn't.
    let stops = c.timers.iter().any(|t| t.get(1).map(String::as_str) == Some("stops-in"));
    let keeps = c.timers.iter().any(|t| t.get(1).is_some_and(|x| x.starts_with("always-on")));
    if stops && !keeps { e.push("a timer stops in an idle state and no timer is always on".into()) }

    // The domains are a tree, and a parent can do a parent's job. Only a parent
    // can kill, so this is what decides who can supervise whom (Q-25).
    if !c.domains.is_empty() {
        let tops: Vec<_> = c.domains.iter().filter(|d| d.head.get(4).map(String::as_str) == Some("top")).collect();
        if tops.len() != 1 { e.push(format!("there must be one top domain, and there are {}", tops.len())) }
        for d in &c.domains {
            let top = d.head.get(4).map(String::as_str) == Some("top");
            let Some(p) = parent_of(d) else {
                if !top { e.push(format!("line {}: domain {} has no parent", d.line, d.head[1])) }
                continue;
            };
            let Some(up) = c.domains.iter().find(|x| x.head[1] == p) else {
                e.push(format!("line {}: {} is under {p}, which isn't a domain", d.line, d.head[1]));
                continue;
            };
            let spawns = up.kids.iter().any(|g| g.head.get(1).map(String::as_str) == Some("own")
                && g.head.get(2).map(String::as_str) == Some("CanSpawn"));
            if !spawns { e.push(format!("line {}: {} can't restart {}: it has no Own<CanSpawn>", d.line, p, d.head[1])) }
            let (mut at, mut depth) = (d, 0);
            while let Some(up) = parent_of(at).and_then(|p| c.domains.iter().find(|x| x.head[1] == p)) {
                depth += 1;
                if up.head[1] == d.head[1] { e.push(format!("line {}: {} is its own ancestor", d.line, d.head[1])); break }
                if depth > MAX_DEPTH { e.push(format!("line {}: {} is more than {MAX_DEPTH} deep", d.line, d.head[1])); break }
                at = up;
            }
        }
    }

    // Grants name real things, in the right domain.
    for d in &c.domains {
        for g in &d.kids {
            if g.head.get(1).map(String::as_str) != Some("port") { continue }
            match c.by_ty(&g.head[2]) {
                None => e.push(format!("line {}: a port on no instance: {}", g.line, g.head[2])),
                Some(i) if i.domain.as_deref() != Some(&d.head[1]) =>
                    e.push(format!("line {}: {} is granted to {} but placed in {:?}", g.line, g.head[2], d.head[1], i.domain)),
                _ => {}
            }
        }
    }
    e
}

/// A protocol's number, from its name. The real one hashes the interface's
/// descriptor (CDS 6.21), so two versions differ.
fn fnv(s: &str) -> u64 { s.bytes().fold(0xcbf29ce484222325, |h, b| (h ^ b as u64).wrapping_mul(0x100000001b3)) }

// ---- Reports ---------------------------------------------------------------

fn report(c: &Chip, classes: &[Class]) -> String {
    let mut o = String::new();
    let _ = writeln!(o, "# {}: generated report\n", c.name);
    let aliases = { let mut s = BTreeMap::new(); for b in &c.blocks { *s.entry((b.1, b.2)).or_insert(0) += 1 } s };
    let mut pages: BTreeMap<u64, BTreeSet<(u64, u64)>> = BTreeMap::new();
    for b in &c.blocks {
        if b.2 >= 1 << 24 { continue }
        for p in b.1 / PAGE..=(b.1 + b.2 - 1) / PAGE { pages.entry(p).or_default().insert((b.1, b.2)); }
    }
    let shared = pages.values().filter(|v| v.len() > 1).count();
    let _ = writeln!(o, "{} blocks in the map, {} distinct, {} pages shared by distinct blocks, {} declared nestings.\n",
        c.blocks.len(), aliases.len(), shared, c.nests.len());
    let claimed = c.blocks.iter().filter(|b| c.claim(b).is_some()).count();
    let _ = writeln!(o, "## Coverage\n\n{claimed} of {} blocks claimed, by {} instances.\n", c.blocks.len(), c.instances.len());
    if !c.unclaimed.is_empty() {
        let _ = writeln!(o, "| Unclaimed | Why |\n|---|---|");
        for (n, why) in &c.unclaimed { let _ = writeln!(o, "| {n} | {why} |"); }
        let _ = writeln!(o);
    }
    let unknown: Vec<&str> = c.instances.iter().filter(|i| i.lines_unknown).map(|i| i.name.as_str()).collect();
    if !unknown.is_empty() { let _ = writeln!(o, "Interrupt lines not known: {}.\n", unknown.join(", ")); }
    let _ = writeln!(o, "## Confinement (rule 9)\n\n| Master | Path | Confined | Trusted base |\n|---|---|---|---|");
    for i in c.instances.iter().filter(|i| i.master.is_some()) {
        let conf = c.confined(i);
        let path = match (i.master.as_deref(), &i.via) {
            (Some("through"), Some(v)) if i.tables != "kernel" => format!("{v}, tables by {}", i.tables),
            (Some("through"), Some(v)) => v.clone(),
            (Some("bypass"), Some(v)) => format!("{v}, in bypass"),
            (Some(m), _) => m.to_string(),
            _ => String::new(),
        };
        let _ = writeln!(o, "| {} | {path} | {} | {} |", i.name, if conf { "yes" } else { "**no**" },
            if conf { "" } else { "its driver" });
    }
    let free = c.instances.iter().filter(|i| i.master.is_some() && !c.confined(i)).count();
    let total = c.instances.iter().filter(|i| i.master.is_some()).count();
    let _ = writeln!(o, "\n{free} of {total} Masters are unconfined.\n");
    if free == total && total > 0 { let _ = writeln!(o, "**No device wall on this chip.**\n"); }
    let _ = writeln!(o, "## Supply\n\n| Supply | Kind | Provider | Depth | Dependents |\n|---|---|---|---|---|");
    fn depth(c: &Chip, s: &Supply) -> usize {
        let mut v = s.under.clone();
        for t in &s.through { if let Some(i) = c.inst(t) { v.extend(i.needs.iter().cloned()) } }
        v.iter().filter_map(|n| c.supply(n)).map(|x| depth(c, x) + 1).max().unwrap_or(0)
    }
    for s in &c.supplies {
        let deps = c.instances.iter().filter(|i| c.all_needs(i).contains(&s.name)).count();
        let _ = writeln!(o, "| {} | {} | {} | {} | {deps} |", s.name, s.kind, s.by.as_deref().unwrap_or("root"), depth(c, s));
    }
    let leases = c.supplies.len();
    let windows = c.instances.iter().filter(|i| i.size > 0).count();
    let streams = c.instances.iter().filter(|i| i.master.is_some()).count();
    let _ = writeln!(o, "\nWorst teardown, an upper bound: {} units ({leases} leases, {windows} windows, {streams} streams; two units per dependent, one per lease).\n",
        2 * windows + 2 * streams + leases);
    let degree = c.instances.iter().map(|i| c.all_needs(i).len()).max().unwrap_or(0);
    let _ = writeln!(o, "Largest bundle: {degree} supplies.\n");
    if !c.idle.is_empty() || !c.timers.is_empty() {
        let _ = writeln!(o, "## Idle\n");
        for i in &c.idle { let _ = writeln!(o, "- state {}", i.join(" ")); }
        for t in &c.timers { let _ = writeln!(o, "- timer {}", t.join(" ")); }
        for l in &c.lines_critical { let _ = writeln!(o, "- critical {l}"); }
        let _ = writeln!(o);
    }
    let typed = c.instances.iter().filter(|i| i.ty.is_some()).count();
    let _ = writeln!(o, "## Language\n\n{} instances, {typed} typed. {} lines of verbatim Rust.", c.instances.len(), c.glue.len());
    let _ = classes;
    o
}

// ---- Emitting --------------------------------------------------------------

fn access(a: &str) -> &str { match a { "ro" => "Ro", "rw" => "Rw", "wo" => "Wo", "bell" => "Bell", o => panic!("access {o}") } }

fn emit_class(o: &mut String, k: &Class) {
    let (c, r) = (&k.name, &k.regs_name);
    if k.opaque {
        let _ = writeln!(o, "pub struct {r}<'l, B>(PhantomData<(&'l (), B)>);\npub struct {c};");
        let _ = writeln!(o, "unsafe impl Class for {c} {{\n    type Regs<'l, B: Base + 'l> = {r}<'l, B>;\n    fn view<'l, B: Base + 'l>(_: Mint<'l, B>) -> {r}<'l, B> {{ {r}(PhantomData) }}\n}}\n");
        return;
    }
    for (t, fields) in &k.bits {
        let _ = writeln!(o, "#[derive(Clone, Copy)]\npub struct {t}(u32);\nimpl Decode for {t} {{ fn from_raw(v: u32) -> Self {{ {t}(v) }} }}\nimpl {t} {{");
        for (f, lo, hi) in fields {
            if lo == hi { let _ = writeln!(o, "    pub fn {f}(self) -> bool {{ self.0 & 1 << {lo} != 0 }}"); }
            else { let _ = writeln!(o, "    pub fn {f}(self) -> u32 {{ (self.0 >> {lo}) & {:#x} }}", (1u64 << (hi - lo + 1)) - 1); }
        }
        let _ = writeln!(o, "    pub fn value(self) -> u32 {{ self.0 }}\n}}");
    }
    for (t, vals) in &k.values {
        let _ = writeln!(o, "/// A value with no constructor: these are all there are.\n#[derive(Clone, Copy)]\npub struct {t}(u32);\nimpl {t} {{");
        for (n, v) in vals { let _ = writeln!(o, "    pub const {n}: {t} = {t}({v:#x});"); }
        let _ = writeln!(o, "}}\nimpl Encode for {t} {{ fn raw(self) -> u32 {{ self.0 }} }}");
    }
    let _ = writeln!(o, "pub struct {r}<'l, B> {{ m: Mint<'l, B> }}\nimpl<'l, B: Base> {r}<'l, B> {{");
    for (n, off, a, t) in &k.regs {
        let ty = t.as_ref().map(|t| format!(", {t}")).unwrap_or_default();
        let _ = writeln!(o, "    #[inline(always)] pub fn {n}(&self) -> Reg<'_, B, {off:#x}, {}{ty}> {{ Reg::of(&self.m) }}", access(a));
    }
    for (n, on, conds) in &k.quiets {
        let (ty, make) = match on.as_str() { "loan" => ("Loan", "quiet"), "attached" => ("Attached", "quiet_attached"), o => panic!("quiet on {o}") };
        let test: Vec<String> = conds.iter().map(|(op, reg, m)| match op.as_str() {
            "clear" => format!("self.{reg}().read() & {m} == 0"),
            "set" => format!("self.{reg}().read() & {m} != 0"),
            "eq" => format!("self.{reg}().read() == {m}"),
            // `m` is a set of values, bit v meaning v.
            "among" => format!("({m}u32).checked_shr(self.{reg}().read()).unwrap_or(0) & 1 != 0"),
            // Four bits a unit, all ones, for as many units as `m` reads. Zero
            // units, or more than fit, proves nothing: a register that reads
            // zero must not pass by having nothing to check.
            "nibbles" => format!("{{ let n = self.{m}().read(); (1..=8).contains(&n) && {{ let f = ((1u64 << (4 * n)) - 1) as u32; self.{reg}().read() & f == f }} }}"),
            "differs" => format!("self.{reg}().read() as u64 != x.addr().value()"),
            o => panic!("quiet test {o}"),
        }).collect();
        // The same test with no proof in it, so that it can be run on its own.
        if !conds.iter().any(|c| c.0 == "differs") {
            let _ = writeln!(o, "    pub fn {n}_now(&self) -> bool {{ {} }}", test.join(" && "));
        }
        let _ = writeln!(o, "    pub fn {n}<'a, I: Instance<Class = {c}>>(&self, x: &'a {ty}<I>) -> Option<Quiet<'a, I>> {{");
        let _ = writeln!(o, "        ({}).then(|| unsafe {{ genesis::{make}(x) }})\n    }}", test.join(" && "));
    }
    let _ = writeln!(o, "}}\npub struct {c};\nunsafe impl Class for {c} {{\n    type Regs<'l, B: Base + 'l> = {r}<'l, B>;");
    let _ = writeln!(o, "    #[inline(always)]\n    fn view<'l, B: Base + 'l>(m: Mint<'l, B>) -> {r}<'l, B> {{ {r} {{ m }} }}\n}}");
    if let Some((t, ps)) = &k.params {
        let items: Vec<String> = ps.iter().map(|(n, ty)| format!("const {n}: {ty};")).collect();
        let _ = writeln!(o, "pub trait {t}: Instance<Class = {c}> {{ {} }}", items.join(" "));
    }
    if let Some(l) = &k.lifecycle { emit_lifecycle(o, l, r); }
    let _ = writeln!(o);
}

fn emit_lifecycle(o: &mut String, l: &Node, r: &str) {
    let (name, start) = (&l.head[1], &l.head[3]);
    let mut states: Vec<&String> = vec![start];
    for s in &l.kids {
        for t in &s.head[1..] { if t.chars().next().unwrap().is_uppercase() && !states.contains(&t) { states.push(t) } }
    }
    let list: Vec<String> = states.iter().map(|s| format!("pub struct {s};")).collect();
    let _ = writeln!(o, "{}", list.join(" "));
    let _ = writeln!(o, "pub struct {name}<'r, 'l, B, S> {{ r: &'r {r}<'l, B>, _s: PhantomData<S> }}");
    let at = |s: &str| format!("impl<'r, 'l, B: Base> {name}<'r, 'l, B, {s}>");
    let next = |s: &str| format!("{name}<'r, 'l, B, {s}>");
    let mk = format!("{name} {{ r: self.r, _s: PhantomData }}");
    for s in &l.kids {
        let h = &s.head;
        match h[0].as_str() {
            "look" => {
                // `look reg.field Yes No`, or `look reg.field among 0x38 Yes No`
                // for a field with several values that mean yes.
                let among = (h[2] == "among").then(|| h[3].clone());
                let (bit, yes, no) = if among.is_some() { (&h[1], &h[4], &h[5]) } else { (&h[1], &h[2], &h[3]) };
                let (reg, field) = bit.split_once('.').unwrap();
                let seen = match &among {
                    Some(m) => format!("({m}u32 >> self.r.{reg}().read().{field}()) & 1 != 0"),
                    None => format!("self.r.{reg}().read().{field}()"),
                };
                let _ = writeln!(o, "pub enum Seen<'r, 'l, B> {{ {no}({}), {yes}({}) }}", next(no), next(yes));
                let _ = writeln!(o, "{} {{\n    pub fn inherit(r: &'r {r}<'l, B>) -> Self {{ {name} {{ r, _s: PhantomData }} }}", at(start));
                let _ = writeln!(o, "    pub fn look(self) -> Seen<'r, 'l, B> {{\n        if {seen} {{ Seen::{yes}({mk}) }}\n        else {{ Seen::{no}({mk}) }}\n    }}\n}}");
            }
            "step" => {
                let (f, a, b, reg, v) = (&h[1], &h[2], &h[3], &h[4], &h[5]);
                let _ = writeln!(o, "{} {{ pub fn {f}(self) -> {} {{ self.r.{reg}().write({v}); {mk} }} }}", at(a), next(b));
            }
            "ring" => {
                let (f, a, reg, v) = (&h[1], &h[2], &h[3], &h[4]);
                let _ = writeln!(o, "{} {{ pub fn {f}(&self, p: Published) {{ self.r.{reg}().ring(p, {v}) }} }}", at(a));
            }
            x => panic!("lifecycle {x}"),
        }
    }
}

fn emit_sequence(o: &mut String, s: &Node) {
    let (name, start) = (&s.head[1], &s.head[3]);
    let low = name.to_lowercase();
    let mut states: Vec<&String> = vec![start];
    for k in &s.kids {
        for t in &k.head[1..] { if t.chars().next().unwrap().is_uppercase() && !states.contains(&t) && k.head[0] != "via" { states.push(t) } }
        if k.head[0] == "via" { for t in &k.head[2..4] { if !states.contains(&t) { states.push(t) } } }
    }
    let _ = writeln!(o, "pub struct Stuck<T> {{ pub at: T, pub why: Refused }}");
    let list: Vec<String> = states.iter().map(|s| format!("pub struct {s};")).collect();
    let _ = writeln!(o, "{}", list.join(" "));
    let _ = writeln!(o, "pub struct {name}<S> {{ _s: PhantomData<S> }}\nfn {low}<S>() -> {name}<S> {{ {name} {{ _s: PhantomData }} }}");
    let _ = writeln!(o, "fn via<P, S, N>(e: &Endpoint<P>, arg: u32, at: {name}<S>) -> Result<{name}<N>, Stuck<{name}<S>>>\nwhere P: Protocol<Req = Step, Gives = ()>,\n{{\n    match e.call(Step {{ arg }}, ()) {{ Ok(_) => Ok({low}()), Err(e) => Err(Stuck {{ at, why: e.why }}) }}\n}}");
    for k in &s.kids {
        let h = &k.head;
        match h[0].as_str() {
            "via" => { let _ = writeln!(o, "impl {name}<{}> {{ pub fn {}(self, e: &Endpoint<{}>) -> Result<{name}<{}>, Stuck<Self>> {{ via(e, {}, self) }} }}", h[2], h[1], h[4], h[3], h[5]); }
            "step" => { let _ = writeln!(o, "impl {name}<{}> {{ pub fn {}(self) -> {name}<{}> {{ {low}() }} }}", h[2], h[1], h[3]); }
            "offer" => { let _ = writeln!(o, "impl {name}<{}> {{\n    /// A lease on this can only be offered from here.\n    pub fn offer(&self) -> u32 {{ 1 }}\n}}", h[1]); }
            x => panic!("sequence {x}"),
        }
    }
    let _ = writeln!(o);
}

fn emit_chip(c: &Chip, classes: &[Class]) -> String {
    let mut o = String::new();
    let _ = writeln!(o, "//! Generated by machc from machine/{}.mach. Do not edit.\n#![no_std]\n#![allow(unused_imports, dead_code)]\nuse core::marker::PhantomData;\nuse classes::*;\nuse qos::*;\n", c.name);
    for r in &c.reexports { let _ = writeln!(o, "pub use classes::{r};"); }
    for k in &c.classes { emit_class(&mut o, k); }
    for i in c.instances.iter().filter(|i| i.ty.is_some()) {
        let t = i.ty.as_ref().unwrap();
        let cl = i.class.as_ref().unwrap();
        let _ = writeln!(o, "#[derive(Clone, Copy)]\npub struct {t};");
        let extra = i.addr_or.map(|m| format!("\n    #[inline(always)]\n    fn device_addr(iova: u64) -> u64 {{ iova | {m:#x} }}\n")).unwrap_or_default();
        let _ = writeln!(o, "unsafe impl Instance for {t} {{ type Class = {cl}; type Base = Fixed<{:#x}>; const ID: u32 = {};{extra} }}", i.va, i.id);
        if let Some((tr, _)) = classes.iter().chain(c.classes.iter()).find(|k| &k.name == cl).and_then(|k| k.params.as_ref()) {
            let items: Vec<String> = i.params.iter().map(|(n, v)| format!("const {n}: bool = {v};")).collect();
            let _ = writeln!(o, "impl {tr} for {t} {{ {} }}", items.join(" "));
        }
        for s in &i.sees { let _ = writeln!(o, "unsafe impl Visible<{t}> for {s} {{}}"); }
        if c.confined(i) { let _ = writeln!(o, "unsafe impl Confined for {t} {{}}"); }
        if i.snoops { let _ = writeln!(o, "unsafe impl Snoops for {t} {{}}"); }
        if let Some(g) = i.within.as_ref().and_then(|g| c.inst(g)).and_then(|g| g.ty.clone()) {
            let _ = writeln!(o, "unsafe impl Within<{g}> for {t} {{}}");
        }
    }
    let _ = writeln!(o);
    for (n, f) in &c.wires { let _ = writeln!(o, "qos::wire!(struct {n} {{ {} }});", f.join(" ")); }
    for p in &c.protocols {
        let _ = writeln!(o, "pub struct {};\nimpl Protocol for {} {{ const ID: u64 = {:#x}; type Req = {}; type Rep = {}; type Gives = {}; type Gets = {}; }}",
            p[0], p[0], fnv(&p[0]), p[1], p[2], p[3], p.get(4).map_or("()", String::as_str));
    }
    let _ = writeln!(o);
    for s in &c.sequences { emit_sequence(&mut o, s); }
    for l in &c.glue { let _ = writeln!(o, "{l}"); }
    let _ = writeln!(o);
    let order = domain_order(c);
    let list: Vec<String> = order.iter().map(|d| format!("(\"{}\", {})", d.head[1],
        parent_of(d).map_or("None".to_string(), |p| format!("Some(\"{p}\")")))).collect();
    let _ = writeln!(o, "/// Domains and their parents, parents first.\npub const DOMAINS: &[(&str, Option<&str>)] = &[{}];\n", list.join(", "));
    for (d, list) in c.domains.iter().zip(all_grants(c)) {
        let name = &d.head[3];
        let (mut fields, mut init) = (String::new(), String::new());
        for g in &list {
            let _ = writeln!(fields, "    pub {}: {},", g.field, g.ty);
            let _ = writeln!(init, "                {}: {},", g.field, g.val);
        }
        let _ = writeln!(o, "pub struct {name} {{\n{fields}}}\nimpl {name} {{\n    /// # Safety\n    /// Call once, from the start-up stub, in the image this was generated for.\n    pub unsafe fn take() -> {name} {{\n        use qos::genesis::*;\n        unsafe {{\n            {name} {{\n{init}            }}\n        }}\n    }}\n}}\n");
    }
    o
}

/// Parents first, so the kernel can build in one pass.
fn domain_order(c: &Chip) -> Vec<&Node> {
    let mut order: Vec<&Node> = c.domains.iter().filter(|d| parent_of(d).is_none()).collect();
    let mut i = 0;
    while i < order.len() {
        let name = order[i].head[1].clone();
        order.extend(c.domains.iter().filter(|k| parent_of(k) == Some(name.as_str())));
        i += 1;
    }
    order
}

/// One field of a `Grants`, and what the kernel puts in its slot. `what` is
/// `None` for what isn't a capability: a typestate value, or a constant.
struct G { field: String, ty: String, val: String, slot: u32, what: Option<GrantIs> }
enum GrantIs { Own(bool), Port(String), Memory(u64), Buffer(u64, u64), Ring(u64, u64), Client(String), Server(String), Trap(u64), Window(u64), Received(String), Child(String) }

/// The one place slots are handed out. `Grants::take` and the manifest are both
/// written from this, so a driver's `port(2)` is what the kernel put in slot 2.
fn all_grants(c: &Chip) -> Vec<Vec<G>> {
    let mut va = 0x5_0000_0000u64;
    let mut all = vec![];
    for d in &c.domains {
        let mut out = vec![];
        let mut slot = 0;
        for g in d.kids.iter().filter(|k| !matches!(k.head[0].as_str(), "budget" | "image")) {
            let (f, kind) = (&g.head[0], g.head[1].as_str());
            slot += 1;
            let (ty, val, what) = match kind {
                "own" => (format!("Own<{}>", g.head[2]), format!("own({slot})"), Some(GrantIs::Own(g.head[2] == "CanSpawn"))),
                "port" => (format!("SupplyPort<{}>", g.head[2]), format!("port({slot})"), Some(GrantIs::Port(g.head[2].clone()))),
                "memory" => { let w = num(&g.head[3]).unwrap(); (format!("Memory<Full, {}>", g.head[2]), format!("memory({slot}, {w})"), Some(GrantIs::Memory(w))) }
                "buffer" => {
                    let w = num(&g.head[2]).unwrap();
                    let v = ("Buffer<Cached>".to_string(), format!("buffer({slot}, {va:#x}, {w})"), Some(GrantIs::Buffer(w, va)));
                    va += (w * 4).max(0x1000_0000);
                    v
                }
                "ring" => {
                    let n = num(&g.head[3]).unwrap();
                    let v = (format!("Ring<{}>", g.head[2]), format!("ring({va:#x}, {n})"), Some(GrantIs::Ring(n, va)));
                    va += 0x1000_0000;
                    v
                }
                "endpoint" => (format!("Endpoint<{}>", g.head[2]), format!("endpoint({slot})"), Some(GrantIs::Client(g.head[2].clone()))),
                "server" => (format!("Server<{}>", g.head[2]), format!("server({slot})"), Some(GrantIs::Server(g.head[2].clone()))),
                "trap" => ("Trap".to_string(), format!("trap({slot})"), Some(GrantIs::Trap(num(&g.head[2]).unwrap()))),
                "window" => {
                    let v = (format!("Window<{}>", g.head[2]), format!("window({slot}, {va:#x})"), Some(GrantIs::Window(va)));
                    va += 0x1000_0000;
                    v
                }
                "received" => ("Received".into(), format!("received({slot}, {})", c.by_ty(&g.head[2]).unwrap().id), Some(GrantIs::Received(g.head[2].clone()))),
                "seq" => (format!("{}<{}>", g.head[2], g.head[3]), format!("{}()", g.head[2].to_lowercase()), None),
                "value" => (g.head[2].clone(), g.head[3..].join(" "), None),
                o => panic!("grant {o}"),
            };
            out.push(G { field: f.clone(), ty, val, slot, what });
        }
        // Only a parent can kill, so a parent is handed its children here.
        for k in c.domains.iter().filter(|k| parent_of(k) == Some(d.head[1].as_str())) {
            slot += 1;
            out.push(G { field: format!("child_{}", k.head[1]), ty: "Child".into(), val: format!("child({slot})"), slot, what: Some(GrantIs::Child(k.head[1].clone())) });
        }
        all.push(out);
    }
    all
}

/// One kernel Endpoint for each protocol that's granted, in a fixed order.
fn endpoint_names(c: &Chip) -> Vec<String> {
    let mut n: BTreeSet<String> = BTreeSet::new();
    for gs in all_grants(c) {
        for g in gs { if let Some(GrantIs::Client(p) | GrantIs::Server(p)) = g.what { n.insert(p); } }
    }
    n.into_iter().collect()
}

/// What the kernel builds. Only for a chip that's stated in full: a manifest with
/// holes in it is worse than none, because the kernel would believe it.
fn emit_manifest(c: &Chip) -> String {
    let order = domain_order(c);
    let dom = |n: &str| order.iter().position(|d| d.head[1] == n).unwrap_or_else(|| panic!("no domain {n}"));
    let inst = |n: &str| c.instances.iter().position(|i| i.name == n).unwrap_or_else(|| panic!("no instance {n}"));
    let sup = |n: &str| c.supplies.iter().position(|s| s.name == n).unwrap_or_else(|| panic!("no supply {n}"));
    let list = |v: Vec<String>| format!("&[{}]", v.join(", "));
    let opt = |x: Option<usize>| x.map_or("None".to_string(), |i| format!("Some({i})"));
    let mut o = format!("// Generated by machc from machine/{}.mach. Do not edit.\nuse manifest::*;\n\npub static MANIFEST: Manifest = Manifest {{\n    chip: \"{}\",\n    domains: &[\n", c.name, c.name);
    for d in &order {
        let budget = d.kids.iter().find(|k| k.head[0] == "budget").map_or(0, |k| num(&k.head[1]).unwrap());
        let image = d.kids.iter().find(|k| k.head[0] == "image").map(|k| k.head[1].as_str()).filter(|i| *i != "pending");
        let _ = writeln!(o, "        Domain {{ name: \"{}\", parent: {}, budget: {budget}, image: {} }},", d.head[1],
            opt(parent_of(d).map(|p| dom(p))), image.map_or("None".to_string(), |i| format!("Some(\"{i}\")")));
    }
    let _ = writeln!(o, "    ],\n    supplies: &[");
    for s in &c.supplies {
        let kind = match s.kind.as_str() { "power" => "Power", "clock" => "Clock", "reset" => "Reset", k => panic!("supply kind {k}") };
        let _ = writeln!(o, "        Supply {{ name: \"{}\", kind: Kind::{kind}, by: {}, under: {}, through: {} }},", s.name,
            opt(if s.root { None } else { s.by.as_deref().map(|b| dom(b)) }),
            list(s.under.iter().map(|u| sup(u).to_string()).collect()), list(s.through.iter().map(|t| inst(t).to_string()).collect()));
    }
    let _ = writeln!(o, "    ],\n    instances: &[");
    for i in &c.instances {
        let _ = writeln!(o, "        Instance {{ name: \"{}\", domain: {}, base: {:#x}, size: {:#x}, needs: {}, lines: {}, streams: {}, via: {}, translator: {}, confined: {} }},",
            i.name, opt(i.domain.as_deref().map(|d| dom(d))), i.base, i.size, list(i.needs.iter().map(|n| sup(n).to_string()).collect()),
            list(i.lines.iter().flatten().map(u64::to_string).collect()), list(i.streams.iter().map(u64::to_string).collect()),
            opt(i.via.as_deref().map(|v| inst(v))), i.translator, c.confined(i));
    }
    let names = endpoint_names(c);
    let ep = |p: &str| names.iter().position(|n| n == p).unwrap_or_else(|| panic!("no endpoint {p}"));
    let _ = writeln!(o, "    ],\n    endpoints: &[");
    for n in &names { let _ = writeln!(o, "        Endpoint {{ name: \"{n}\", protocol: {:#x} }},", fnv(n)); }
    let _ = writeln!(o, "    ],\n    grants: &[");
    let by_ty = |t: &str| c.instances.iter().position(|i| i.ty.as_deref() == Some(t)).unwrap_or_else(|| panic!("no type {t}"));
    for (d, gs) in c.domains.iter().zip(all_grants(c)) {
        for g in &gs {
            let Some(w) = &g.what else { continue };
            let what = match w {
                GrantIs::Own(s) => format!("What::Own {{ spawn: {s} }}"),
                GrantIs::Port(t) => format!("What::Port({})", by_ty(t)),
                GrantIs::Memory(n) => format!("What::Memory {{ words: {n} }}"),
                GrantIs::Buffer(n, v) => format!("What::Buffer {{ words: {n}, va: {v:#x} }}"),
                GrantIs::Ring(n, v) => format!("What::Ring {{ entries: {n}, va: {v:#x} }}"),
                GrantIs::Client(p) => format!("What::Client({})", ep(p)),
                GrantIs::Server(p) => format!("What::Server({})", ep(p)),
                GrantIs::Trap(f) => format!("What::Trap {{ function: {f:#x} }}"),
                GrantIs::Window(v) => format!("What::Window {{ va: {v:#x} }}"),
                GrantIs::Received(t) => format!("What::Received({})", by_ty(t)),
                GrantIs::Child(k) => format!("What::Child({})", dom(k)),
            };
            let _ = writeln!(o, "        Grant {{ domain: {}, slot: {}, what: {what} }},", dom(&d.head[1]), g.slot);
        }
    }
    let _ = writeln!(o, "    ],\n}};");
    o
}

fn emit_classes(ks: &[Class], glue: &[String]) -> String {
    let mut o = String::from("//! Generated by machc from machine/classes.mach. Do not edit.\n#![no_std]\n#![allow(unused_imports, dead_code)]\nuse core::marker::PhantomData;\nuse qos::*;\n\n");
    for k in ks { emit_class(&mut o, k); }
    for l in glue { o.push_str(l); o.push('\n'); }
    o
}

// ---- Placing ---------------------------------------------------------------

/// Gives each typed instance an id and a fixed address. A member of a page
/// group keeps its offset in the page, since the page is what gets mapped.
fn place(c: &mut Chip) {
    let mut va = 0x4_0000_0000u64;
    let mut id = c.id_base;
    let at: Vec<usize> = (0..c.instances.len()).filter(|&i| c.instances[i].ty.is_some() && c.instances[i].within.is_none()).collect();
    for i in at {
        c.instances[i].va = va;
        id += 1;
        c.instances[i].id = id;
        va += c.instances[i].size.max(PAGE).next_multiple_of(PAGE);
    }
    let groups: Vec<(String, u64, u64)> = c.instances.iter().map(|i| (i.name.clone(), i.base, i.va)).collect();
    for x in c.instances.iter_mut().filter(|i| i.ty.is_some() && i.within.is_some()) {
        let g = groups.iter().find(|g| Some(&g.0) == x.within.as_ref());
        if let Some((_, b, v)) = g {
            x.va = v + (x.base - b);
            id += 1;
            x.id = id;
        }
    }
}

// ---- Driver ----------------------------------------------------------------

fn load(p: &Path) -> Vec<Node> { expand(parse(&fs::read_to_string(p).unwrap_or_else(|e| panic!("{}: {e}", p.display())))) }

fn main() {
    let a: Vec<String> = env::args().collect();
    if a.len() < 3 { eprintln!("usage: machc <machine-dir> <out-dir> | machc --check <file> <machine-dir>"); process::exit(2) }
    if a[1] == "--check" {
        let dir = Path::new(&a[3]);
        let classes: Vec<Class> = load(&dir.join("classes.mach")).iter().filter(|n| n.head[0] == "class").map(class_of).collect();
        let mut c = read_chip(&load(Path::new(&a[2])), &dir.join("maps"));
        place(&mut c);
        let e = check(&c, &classes);
        for x in &e { println!("{x}") }
        process::exit(if e.is_empty() { 0 } else { 1 });
    }
    let (dir, out) = (Path::new(&a[1]), Path::new(&a[2]));
    fs::create_dir_all(out).unwrap();
    let top = load(&dir.join("classes.mach"));
    let classes: Vec<Class> = top.iter().filter(|n| n.head[0] == "class").map(class_of).collect();
    let glue: Vec<String> = top.iter().filter(|n| n.head[0] == "rust").flat_map(|n| n.raw.clone()).collect();
    fs::write(out.join("classes.rs"), emit_classes(&classes, &glue)).unwrap();
    let mut bad = 0;
    for name in ["sky1", "q8b", "k3", "virt"] {
        let mut c = read_chip(&load(&dir.join(format!("{name}.mach"))), &dir.join("maps"));
        place(&mut c);
        let e = check(&c, &classes);
        for x in &e { eprintln!("{name}: {x}") }
        bad += e.len();
        fs::write(out.join(format!("{name}.rs")), emit_chip(&c, &classes)).unwrap();
        fs::write(out.join(format!("{name}-report.md")), report(&c, &classes)).unwrap();
        if c.complete && e.is_empty() { fs::write(out.join(format!("{name}_manifest.rs")), emit_manifest(&c)).unwrap() }
    }
    process::exit(if bad == 0 { 0 } else { 1 });
}
