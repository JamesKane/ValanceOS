//! Sky1's generated manifest, and every rule broken in it one at a time. A rule
//! that passes on good data proves nothing, so each must also fail on bad.
use manifest::*;
use manifest_check::sky1::MANIFEST as M;

fn leak<T: Clone>(s: &[T]) -> &'static mut [T] { Box::leak(s.to_vec().into_boxed_slice()) }
fn domains(f: impl FnOnce(&mut [Domain])) -> Manifest { let d = leak(M.domains); f(d); Manifest { domains: d, ..M } }
fn instances(f: impl FnOnce(&mut [Instance])) -> Manifest { let d = leak(M.instances); f(d); Manifest { instances: d, ..M } }
fn supplies(f: impl FnOnce(&mut [Supply])) -> Manifest { let d = leak(M.supplies); f(d); Manifest { supplies: d, ..M } }
fn grants(f: impl FnOnce(&mut [Grant])) -> Manifest { let d = leak(M.grants); f(d); Manifest { grants: d, ..M } }
fn inst(n: &str) -> usize { M.instances.iter().position(|i| i.name == n).unwrap() }
fn dom(n: &str) -> usize { M.domains.iter().position(|d| d.name == n).unwrap() }
fn sup(n: &str) -> usize { M.supplies.iter().position(|s| s.name == n).unwrap() }

#[test]
fn sky1_is_valid_and_says_what_was_described() {
    assert_eq!(M.validate(), Ok(()));
    assert_eq!(M.chip, "sky1");
    assert_eq!(M.domains[0].name, "root");
    let dpu = &M.instances[inst("dpu2")];
    assert_eq!((dpu.base, dpu.lines, dpu.streams, dpu.confined), (0x140f0000, &[320][..], &[12, 13, 15, 16, 17][..], true));
    assert!(!M.instances[inst("gpu")].confined);
    assert_eq!(M.instances[inst("gpu")].lines, [237, 238, 239]);
    assert_eq!(M.instances[inst("npu")].streams, [30]);
    assert_eq!(M.instances[inst("spi0")].lines, [294], "an SPI number, not the GSIV of 326");
    assert_eq!(M.instances[inst("vpu")].lines, [326]);
    assert_eq!(M.instances[inst("uart2")].base, 0x040d0000, "the board's console");
    assert_eq!(M.instances[inst("uart2")].lines, [298]);
    assert_eq!(M.instances[inst("pcie_x1_1")].lines, [445, 446, 447, 448]);
    assert!(M.instances[inst("pcie_x8")].confined);
    assert_eq!(M.instances[inst("gic_its")].domain, None, "the kernel's");
}

/// The slots `Grants::take` hands out are the slots the kernel fills, read
/// back out of the generated Rust rather than assumed.
#[test]
fn the_slots_in_the_code_are_the_slots_in_the_manifest() {
    let code = std::fs::read_to_string(concat!(env!("OUT_DIR"), "/sky1.rs")).unwrap();
    let mut seen = 0;
    for (name, grants_struct) in [("root", "RootGrants"), ("display", "Grants"), ("power", "PowerGrants"), ("video", "VideoGrants"), ("scmi", "ScmiGrants"), ("aml", "AmlGrants"), ("scene", "SceneGrants")] {
        let at = code.find(&format!("impl {grants_struct} {{")).unwrap();
        let body = &code[at..at + code[at..].find("\n}\n").unwrap()];
        let d = dom(name) as u16;
        for l in body.lines() {
            let l = l.trim();
            let Some((_, call)) = l.split_once(": ") else { continue };
            let Some((kind, rest)) = call.split_once('(') else { continue };
            let n = rest.split([',', ')']).next().unwrap();
            let Ok(slot) = n.parse::<u32>() else { continue };
            let g = M.grants.iter().find(|g| g.domain == d && g.slot == slot).unwrap_or_else(|| panic!("{name} slot {slot}: {l}"));
            let same = matches!((kind, g.what), ("own", What::Own { .. }) | ("port", What::Port(_)) | ("memory", What::Memory { .. })
                | ("buffer", What::Buffer { .. }) | ("endpoint", What::Client(_)) | ("server", What::Server(_)) | ("trap", What::Trap { .. }) | ("window", What::Window { .. })
                | ("received", What::Received(_)) | ("child", What::Child(_)));
            assert!(same, "{name} slot {slot}: code says {kind}, manifest says {:?}", g.what);
            seen += 1;
        }
    }
    assert!(seen > 15, "only {seen} slots compared");
}

#[test]
fn a_port_is_on_the_instance_its_name_says() {
    let d = dom("display") as u16;
    assert!(M.grants.iter().any(|g| g.domain == d && g.what == What::Port(inst("dpu4") as u16)));
    assert!(M.grants.iter().any(|g| g.domain == d && g.what == What::Port(inst("gpu") as u16)));
}

#[test]
fn every_rule_can_fail() {
    let i = inst("dpu0");
    let check = |m: Manifest, want: Bad| assert_eq!(m.validate(), Err(want));
    check(domains(|x| x[0].parent = Some(1)), Bad::NoRoot);
    check(domains(|x| x[2].parent = None), Bad::TwoRoots(2));
    check(domains(|x| x[1].parent = Some(3)), Bad::ParentAfterChild(1));
    check(Manifest { domains: &[], ..M }, Bad::NoRoot);
    let vid = dom("sensors");
    check(domains(|x| x[vid].budget = 1), Bad::BudgetUnusable(vid));
    check(supplies(|x| x[sup("aclk0")].by = Some(99)), Bad::Dangling("supply by", sup("aclk0")));
    check(supplies(|x| x[sup("pd_dpu0")].through = &[]), Bad::SupplyNoRoot(sup("pd_dpu0")));
    let (a, b) = (sup("aclk0") as u16, sup("pd_dpu0"));
    let cyc: &'static [u16] = Box::leak(vec![a].into_boxed_slice());
    assert!(matches!(supplies(|x| x[b].under = cyc).validate(), Err(Bad::SupplyCycle(_))));
    check(instances(|x| x[i].domain = Some(99)), Bad::Dangling("instance domain", i));
    check(instances(|x| x[i].via = None), Bad::ConfinedWrong(i));
    let g = inst("gpu");
    check(instances(|x| { x[g].confined = true }), Bad::ConfinedWrong(g));
    let (s0, s1) = (inst("spi0"), inst("spi1"));
    check(instances(|x| x[s1].lines = &[294]), Bad::LineTwice(294));
    check(instances(|x| x[s0].lines = &[295, 295]), Bad::LineTwice(295));
    let (d0, d1) = (inst("dpu0"), inst("dpu1"));
    check(instances(|x| x[d1].streams = &[0]), Bad::StreamTwice(0));
    check(instances(|x| x[d0].streams = &[1, 1]), Bad::StreamTwice(1));
    let (p, q) = (inst("i2c0"), inst("i2c1"));
    check(instances(|x| x[q].base = x[p].base + 0x8000), Bad::WindowsMeet(p, q));
    // Two windows, no overlap, one page, two domains.
    let (m, n) = (inst("mbox_pm"), inst("shmem_pm"));
    assert_eq!(instances(|x| x[n].domain = Some(dom("bus") as u16)).validate(), Err(Bad::WindowsMeet(m, n)));
    let port = M.grants.iter().position(|g| matches!(g.what, What::Port(_))).unwrap();
    check(grants(|x| x[port].what = What::Port(99)), Bad::Dangling("grant instance", port));
    check(grants(|x| x[port].what = What::Port(inst("vpu") as u16)), Bad::PortInWrongDomain(port));
    let child = M.grants.iter().position(|g| matches!(g.what, What::Child(_))).unwrap();
    check(grants(|x| x[child].domain = dom("display") as u16), Bad::ChildMisplaced(child));
    let second = M.grants.iter().enumerate().skip(1).find(|(k, g)| g.domain == M.grants[k - 1].domain).unwrap().0;
    check(grants(|x| x[second].slot = x[second - 1].slot), Bad::SlotTwice(second));
    let own = M.grants.iter().position(|g| g.domain == 0 && matches!(g.what, What::Own { .. })).unwrap();
    assert_eq!(grants(|x| x[own].what = What::Own { spawn: false }).validate(), Err(Bad::ParentCantSpawn(1)));
    assert!(matches!(grants(|x| x[own].what = What::Memory { words: 1 }).validate(), Err(Bad::BudgetUnusable(0))));
}

fn ep(n: &str) -> u16 { M.endpoints.iter().position(|e| e.name == n).unwrap() as u16 }
fn holder(w: What) -> usize { M.grants.iter().position(|g| g.what == w).unwrap() }

#[test]
fn every_endpoint_is_answered_and_nobody_waits_on_themselves() {
    assert_eq!(M.endpoints.iter().map(|e| e.name).collect::<Vec<_>>(), ["Acpi", "Handover", "ScmiMbox", "ScmiSmc"]);
    let served_by = |n: &str| M.domains[M.grants[holder(What::Server(ep(n)))].domain as usize].name;
    assert_eq!((served_by("ScmiSmc"), served_by("ScmiMbox"), served_by("Acpi"), served_by("Handover")), ("scmi", "scmi", "aml", "scene"));
    assert_eq!(M.grants[holder(What::Trap { function: 0xc200_0001 })].domain as usize, dom("scmi"), "SCMI over SMC, and nobody else");

    let check = |m: Manifest, want: Bad| assert_eq!(m.validate(), Err(want));
    let (s, c) = (ep("Handover"), holder(What::Client(ep("Handover"))));
    let srv = holder(What::Server(s));
    check(grants(|x| x[srv].what = What::Memory { words: 1 }), Bad::NoServer(s as usize));
    check(grants(|x| x[c].what = What::Memory { words: 1 }), Bad::NoClient(s as usize));
    check(grants(|x| x[c].what = What::Server(s)), Bad::TwoServers(s as usize));
    check(grants(|x| x[c].domain = x[srv].domain), Bad::CallsItself(s as usize));
    check(grants(|x| x[c].what = What::Client(99)), Bad::Dangling("grant endpoint", c));

    // A grant moved to another domain needs a slot that's free there.
    let moved = |x: &mut [Grant], at: usize, to: &str, slot: u32| { x[at].domain = dom(to) as u16; x[at].slot = slot };
    // display calls scene. Have scene call back, and each waits for the other.
    let (client, server) = (holder(What::Client(ep("Acpi"))), holder(What::Server(ep("Acpi"))));
    assert_eq!(grants(|x| { moved(x, client, "scene", 100); moved(x, server, "display", 101) }).validate(), Err(Bad::CallCycle(dom("display"))));
    // The long way round: power calls scmi, scmi calls scene, and scene calls power.
    let handover = holder(What::Client(ep("Handover")));
    let round = grants(|x| { moved(x, handover, "scmi", 102); moved(x, client, "scene", 100); moved(x, server, "power", 103) });
    assert_eq!(round.validate(), Err(Bad::CallCycle(dom("power"))));

    let t = holder(What::Trap { function: 0xc200_0001 });
    check(grants(|x| x[t].what = What::Trap { function: 0 }), Bad::Trap(t));
    let spare = M.grants.iter().position(|g| matches!(g.what, What::Memory { .. })).unwrap();
    assert!(matches!(grants(|x| x[spare].what = What::Trap { function: 0xc200_0001 }).validate(), Err(Bad::Trap(_))), "held twice");
    let many: Vec<Domain> = (0..=MAX_DOMAINS as u16).map(|i| Domain { name: "d", parent: if i == 0 { None } else { Some(0) }, budget: 0, image: None }).collect();
    let kids: Vec<Grant> = std::iter::once(Grant { domain: 0, slot: 1, what: What::Own { spawn: true } })
        .chain((1..=MAX_DOMAINS as u16).map(|i| Grant { domain: 0, slot: 1 + i as u32, what: What::Child(i) })).collect();
    let big = Manifest { chip: "t", domains: Box::leak(many.into_boxed_slice()), supplies: &[], instances: &[], endpoints: &[], grants: Box::leak(kids.into_boxed_slice()) };
    assert_eq!(big.validate(), Err(Bad::TooManyDomains));
}

#[test]
fn too_deep_is_refused() {
    let chain: Vec<Domain> = (0..=(MAX_DEPTH + 1) as u16).map(|i| Domain { name: "d", parent: i.checked_sub(1), budget: 0, image: None }).collect();
    let m = Manifest { chip: "t", domains: Box::leak(chain.into_boxed_slice()), supplies: &[], instances: &[], endpoints: &[], grants: &[] };
    assert_eq!(m.validate(), Err(Bad::TooDeep(MAX_DEPTH + 1)));
}

/// A manifest names images and a bundle holds them, and the kernel needs both to
/// agree, on the names and on the chip the programs were linked for.
#[test]
fn a_bundle_has_to_supply_what_the_manifest_names() {
    use bootimage::{Bundle, EXEC, READ, write::{Part, bundle, image}};
    let one = image(0x10000, 0x1000, &[Part { va: 0x10000, mem_len: 0x1000, flags: READ | EXEC, data: &[0; 4] }]).unwrap();
    let names: Vec<&str> = M.images().collect();
    assert_eq!(names, ["drv_dpu", "srv_power", "drv_vpu"]);
    let supplied = |b: &Bundle| names.iter().all(|n| b.find(n).is_some());

    let all: Vec<(&str, &[u8])> = names.iter().map(|n| (*n, one.as_slice())).collect();
    let b = bundle("sky1", &all).unwrap();
    let x = Bundle::parse(&b).unwrap();
    assert!(supplied(&x));
    assert_eq!(x.for_chip(M.chip), Ok(()));

    let b = bundle("sky1", &all[..2]).unwrap();
    assert!(!supplied(&Bundle::parse(&b).unwrap()), "one is missing");
    let b = bundle("k3", &all).unwrap();
    assert!(Bundle::parse(&b).unwrap().for_chip(M.chip).is_err(), "linked for another chip");
}
