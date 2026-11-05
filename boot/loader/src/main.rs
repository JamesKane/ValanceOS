//! The UEFI loader: reads the boot image, checks it while the firmware can still
//! say so, loads the kernel out of it, gathers entropy, and hands over.
//!
//! No crates (tier 0, doc 10), so the UEFI structures are here, as much of them as
//! this uses. `docs/kernel/08-handoff.md` states what the kernel finds at entry.
//! All the logic that can run on a host is in `handoff` and `bootimage`: this
//! is what can't, and it is the only `unsafe` in the boot path.
#![no_std]
#![no_main]
use bootimage::{Bundle, sha256};
use core::{arch::asm, ffi::c_void, panic::PanicInfo, ptr, slice};
use handoff::*;

type Status = usize;
type Handle = *mut c_void;
const OK: Status = 0;
const PAGE_BYTES: usize = 4096;

#[repr(C)]
struct Guid(u32, u16, u16, [u8; 8]);
const LOADED_IMAGE: Guid = Guid(0x5b1b31a1, 0x9562, 0x11d2, [0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b]);
const SIMPLE_FS: Guid = Guid(0x964e5b22, 0x6459, 0x11d2, [0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b]);
const RNG: Guid = Guid(0x3152bca5, 0xeade, 0x433d, [0x86, 0x2e, 0xc0, 0x1c, 0xdc, 0x29, 0x1f, 0x44]);
const ACPI20: Guid = Guid(0x8868e871, 0xe4f1, 0x11d3, [0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81]);
const DTB: Guid = Guid(0xb1b621d5, 0xf19c, 0x41a5, [0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0]);
fn same(a: &Guid, b: &Guid) -> bool { a.0 == b.0 && a.1 == b.1 && a.2 == b.2 && a.3 == b.3 }

#[repr(C)]
struct TableHeader { signature: u64, revision: u32, size: u32, crc: u32, reserved: u32 }
#[repr(C)]
struct TextOut { reset: usize, output: unsafe extern "efiapi" fn(*mut TextOut, *const u16) -> Status }
#[repr(C)]
struct ConfigEntry { guid: Guid, table: *const c_void }
#[repr(C)]
struct SystemTable {
    header: TableHeader, vendor: *const u16, revision: u32,
    in_handle: Handle, con_in: *mut c_void, out_handle: Handle, con_out: *mut TextOut, err_handle: Handle, err: *mut c_void,
    runtime: *mut c_void, boot: *const BootServices, entries: usize, config: *const ConfigEntry,
}
#[repr(C)]
struct BootServices {
    header: TableHeader,
    raise_tpl: usize, restore_tpl: usize,
    allocate_pages: unsafe extern "efiapi" fn(u32, u32, usize, *mut u64) -> Status,
    free_pages: usize,
    get_memory_map: unsafe extern "efiapi" fn(*mut usize, *mut u8, *mut usize, *mut usize, *mut u32) -> Status,
    allocate_pool: usize, free_pool: usize,
    create_event: usize, set_timer: usize, wait_for_event: usize, signal_event: usize, close_event: usize, check_event: usize,
    install_protocol: usize, reinstall_protocol: usize, uninstall_protocol: usize,
    handle_protocol: unsafe extern "efiapi" fn(Handle, *const Guid, *mut *mut c_void) -> Status,
    reserved: usize, register_notify: usize, locate_handle: usize, locate_device_path: usize, install_config: usize,
    load_image: usize, start_image: usize, exit: usize, unload_image: usize,
    exit_boot_services: unsafe extern "efiapi" fn(Handle, usize) -> Status,
    next_count: usize, stall: usize, set_watchdog: usize,
    connect: usize, disconnect: usize, open_protocol: usize, close_protocol: usize, open_info: usize,
    protocols_per_handle: usize, locate_handle_buffer: usize,
    locate_protocol: unsafe extern "efiapi" fn(*const Guid, *mut c_void, *mut *mut c_void) -> Status,
}
#[repr(C)]
struct LoadedImage { revision: u32, parent: Handle, system: *mut SystemTable, device: Handle }
#[repr(C)]
struct SimpleFs { revision: u64, open_volume: unsafe extern "efiapi" fn(*mut SimpleFs, *mut *mut File) -> Status }
#[repr(C)]
struct File {
    revision: u64,
    open: unsafe extern "efiapi" fn(*mut File, *mut *mut File, *const u16, u64, u64) -> Status,
    close: usize, delete: usize,
    read: unsafe extern "efiapi" fn(*mut File, *mut usize, *mut u8) -> Status,
    write: usize,
    get_position: unsafe extern "efiapi" fn(*mut File, *mut u64) -> Status,
    set_position: unsafe extern "efiapi" fn(*mut File, u64) -> Status,
}
#[repr(C)]
struct Rng { get_info: usize, get_rng: unsafe extern "efiapi" fn(*mut Rng, *const Guid, usize, *mut u8) -> Status }
/// As the firmware lays one out. Its stride is what it says, not this size.
#[repr(C)]
struct Descriptor { kind: u32, _pad: u32, base: u64, virt: u64, pages: u64, attribute: u64 }

const ALLOCATE_ANY: u32 = 0;
const ALLOCATE_ADDRESS: u32 = 2;
const LOADER_CODE: u32 = 1;
const LOADER_DATA: u32 = 2;

struct Efi { con: *mut TextOut, boot: *const BootServices }
impl Efi {
    fn say(&self, s: &str) {
        // A short line at a time, because there's no heap to convert into.
        let mut b = [0u16; 128];
        for chunk in s.as_bytes().chunks(126) {
            for (o, c) in b.iter_mut().zip(chunk) { *o = *c as u16 }
            b[chunk.len()] = 0;
            // SAFETY: the firmware's own table, and a NUL-terminated string.
            unsafe { ((*self.con).output)(self.con, b.as_ptr()) };
        }
    }
    fn pages(&self, how: u32, kind: u32, at: u64, bytes: usize) -> Result<u64, &'static str> {
        let mut a = at;
        // SAFETY: as `say`. `a` outlives the call.
        match unsafe { ((*self.boot).allocate_pages)(how, kind, bytes.div_ceil(PAGE_BYTES), &mut a) } {
            OK => Ok(a),
            _ => Err("no memory there"),
        }
    }
    /// The whole of a file on the volume this loader came from, in pages of its own.
    fn read(&self, image: Handle, name: &[u16]) -> Result<(u64, usize), &'static str> {
        // SAFETY: each pointer is one the firmware just gave us, used as the
        // protocol says, and the buffer is as long as the length we pass.
        unsafe {
            let mut p = ptr::null_mut();
            if ((*self.boot).handle_protocol)(image, &LOADED_IMAGE, &mut p) != OK { return Err("no loaded image protocol") }
            let device = (*(p as *mut LoadedImage)).device;
            if ((*self.boot).handle_protocol)(device, &SIMPLE_FS, &mut p) != OK { return Err("not loaded from a file system") }
            let fs = p as *mut SimpleFs;
            let mut root = ptr::null_mut();
            if ((*fs).open_volume)(fs, &mut root) != OK { return Err("can't open the volume") }
            let mut f = ptr::null_mut();
            if ((*root).open)(root, &mut f, name.as_ptr(), 1, 0) != OK { return Err("no boot image at \\valance\\boot.img") }
            let mut len = 0u64;
            if ((*f).set_position)(f, u64::MAX) != OK || ((*f).get_position)(f, &mut len) != OK || ((*f).set_position)(f, 0) != OK { return Err("can't size the boot image") }
            let at = self.pages(ALLOCATE_ANY, LOADER_DATA, 0, len as usize)?;
            let mut n = len as usize;
            if ((*f).read)(f, &mut n, at as *mut u8) != OK || n != len as usize { return Err("can't read the boot image") }
            Ok((at, n))
        }
    }
}

/// What this CPU's random instruction gives, if it has one. Asking `ID_AA64ISAR0`
/// first, because the instruction traps where it's missing.
fn cpu_random(out: &mut [u8; 32]) -> bool {
    let id: u64;
    // SAFETY: reads an ID register, and has no effect.
    unsafe { asm!("mrs {}, ID_AA64ISAR0_EL1", out(reg) id) };
    if (id >> 60) & 0xf == 0 { return false }
    for c in out.chunks_exact_mut(8) {
        let (v, failed): (u64, u64);
        // SAFETY: the ID register says this exists. It's RNDR, by number, which
        // sets Z when it has nothing to give.
        unsafe { asm!("mrs {v}, S3_3_C2_C4_0", "cset {f}, eq", v = out(reg) v, f = out(reg) failed) };
        if failed != 0 { return false }
        c.copy_from_slice(&v.to_le_bytes());
    }
    true
}

/// A seed for this boot, and where it came from. Everything goes in the hash, so
/// a poor source can't weaken a good one.
fn seed(efi: &Efi) -> ([u8; 32], u32) {
    let (mut pool, mut from) = ([0u8; 72], 0);
    let mut p = ptr::null_mut();
    // SAFETY: the protocol as the firmware gave it, and a 32-byte buffer.
    unsafe {
        if ((*efi.boot).locate_protocol)(&RNG, ptr::null_mut(), &mut p) == OK {
            let r = p as *mut Rng;
            if ((*r).get_rng)(r, ptr::null(), 32, pool.as_mut_ptr()) == OK { from |= FROM_FIRMWARE }
        }
    }
    let mut cpu = [0u8; 32];
    if cpu_random(&mut cpu) {
        pool[32..64].copy_from_slice(&cpu);
        from |= FROM_CPU;
    }
    let t: u64;
    // SAFETY: reads the counter.
    unsafe { asm!("mrs {}, CNTPCT_EL0", out(reg) t) };
    pool[64..72].copy_from_slice(&t.to_le_bytes());
    (sha256(&pool), if from == 0 { FROM_COUNTER } else { from })
}

fn level() -> u32 {
    let v: u64;
    // SAFETY: reads a status register.
    unsafe { asm!("mrs {}, CurrentEL", out(reg) v) };
    ((v >> 2) & 3) as u32
}

fn add_map(m: &mut Regions, buf: &[u8], stride: usize) -> Result<(), Bad> {
    for d in buf.chunks_exact(stride) {
        // SAFETY: `stride` is at least a descriptor, by the check in `load`, and
        // the firmware wrote this. Read unaligned, since a stride needn't align it.
        let d = unsafe { ptr::read_unaligned(d.as_ptr() as *const Descriptor) };
        let kind = match d.kind {
            1 | 2 | 3 | 4 | 7 => Kind::Free,
            5 | 6 => Kind::Runtime,
            8 => Kind::Unusable,
            9 => Kind::Tables,
            // MMIO isn't memory, and the machine description has it.
            11 | 12 => continue,
            _ => Kind::Reserved,
        };
        m.claim(d.base, d.pages * PAGE, kind)?;
    }
    Ok(())
}

/// Keeps a table safe from being taken for free memory, without moving it out of
/// what the firmware already reserved.
fn keep(m: &mut Regions, at: u64, bytes: u64) -> Result<(), Bad> {
    let (a, e) = (at & !(PAGE - 1), (at + bytes).next_multiple_of(PAGE));
    let free = m.as_slice().iter().any(|r| r.kind == Kind::Free && r.base < e && a < r.end());
    if free { m.claim(a, e - a, Kind::Tables)? }
    Ok(())
}

fn bad(_: Bad) -> &'static str { "the handoff doesn't check out" }

fn load(image: Handle, st: *const SystemTable, efi: &Efi) -> Result<(), &'static str> {
    // "\valance\boot.img" in UTF-16.
    let mut name = [0u16; 18];
    for (o, c) in name.iter_mut().zip(b"\\valance\\boot.img") { *o = *c as u16 }
    let (bundle_at, bundle_len) = efi.read(image, &name)?;
    // SAFETY: `read` gave us these pages and filled them.
    let bytes = unsafe { slice::from_raw_parts(bundle_at as *const u8, bundle_len) };
    // Here, because after this the firmware can't tell anyone.
    let bundle = Bundle::parse(bytes).map_err(|_| "the boot image is damaged")?;
    let kernel = bundle.find("kernel").ok_or("the boot image has no kernel")?;

    let mut spans = [(0u64, 0u64); bootimage::MAX_SEGMENTS];
    let mut n = 0;
    for s in kernel.segments() {
        let len = s.mem_len.next_multiple_of(PAGE);
        efi.pages(ALLOCATE_ADDRESS, LOADER_CODE, s.va, len as usize).map_err(|_| "the kernel's address is taken")?;
        // SAFETY: those pages are ours now, and the MMU is an identity map.
        unsafe {
            ptr::write_bytes(s.va as *mut u8, 0, len as usize);
            ptr::copy_nonoverlapping(kernel.payload(&s).as_ptr(), s.va as *mut u8, s.file_len as usize);
        }
        spans[n] = (s.va, len);
        n += 1;
    }
    let stack = efi.pages(ALLOCATE_ANY, LOADER_DATA, 0, kernel.stack as usize)?;
    let block_bytes = HEADER + MAX_REGIONS * REGION_BYTES;
    let block = efi.pages(ALLOCATE_ANY, LOADER_DATA, 0, block_bytes)?;
    let map_bytes = 256 * 1024;
    let map_at = efi.pages(ALLOCATE_ANY, LOADER_DATA, 0, map_bytes)?;

    let (seed, entropy) = seed(efi);
    let (mut rsdp, mut dtb) = (0, 0);
    // SAFETY: the firmware's table, of the length it states.
    for e in unsafe { slice::from_raw_parts((*st).config, (*st).entries) } {
        if same(&e.guid, &ACPI20) { rsdp = e.table as u64 }
        if same(&e.guid, &DTB) { dtb = e.table as u64 }
    }
    // A devicetree says its own size, big-endian, at offset 4.
    // SAFETY: the firmware says one is there.
    let dtb_len = if dtb != 0 { u32::from_be(unsafe { ptr::read_unaligned((dtb + 4) as *const u32) }) as u64 } else { 0 };

    // A map can change between reading it and leaving, and leaving then fails,
    // so this goes round again. Nothing here may allocate.
    for _ in 0..3 {
        let (mut size, mut key, mut stride, mut version) = (map_bytes, 0usize, 0usize, 0u32);
        // SAFETY: the buffer is `map_bytes` long, and the rest outlive the call.
        if unsafe { ((*efi.boot).get_memory_map)(&mut size, map_at as *mut u8, &mut key, &mut stride, &mut version) } != OK { return Err("can't read the memory map") }
        if stride < size_of::<Descriptor>() { return Err("a memory map entry is too short") }
        let mut map = Regions::new();
        // SAFETY: the firmware just wrote `size` bytes there.
        add_map(&mut map, unsafe { slice::from_raw_parts(map_at as *const u8, size) }, stride).map_err(bad)?;
        for &(a, l) in &spans[..n] { map.claim(a, l, Kind::Kernel).map_err(bad)? }
        map.claim(bundle_at, (bundle_len as u64).next_multiple_of(PAGE), Kind::Bundle).map_err(bad)?;
        map.claim(stack, kernel.stack, Kind::Stack).map_err(bad)?;
        map.claim(block, (block_bytes as u64).next_multiple_of(PAGE), Kind::Handoff).map_err(bad)?;
        if rsdp != 0 { keep(&mut map, rsdp, 36).map_err(bad)? }
        if dtb != 0 { keep(&mut map, dtb, dtb_len).map_err(bad)? }
        let facts = Facts { seed, entropy, level: level(), at: block, rsdp, dtb, bundle: bundle_at, bundle_len: bundle_len as u64, stack_top: stack + kernel.stack };
        // SAFETY: pages of our own, `block_bytes` long.
        write(unsafe { slice::from_raw_parts_mut(block as *mut u8, block_bytes) }, &facts, &map).map_err(bad)?;
        // SAFETY: the key is from the map just read.
        if unsafe { ((*efi.boot).exit_boot_services)(image, key) } == OK {
            // The firmware has gone: nothing above may be called again.
            clean(&spans[..n], bundle_at, bundle_len as u64, block, block_bytes as u64);
            // SAFETY: the kernel is in place, and this doesn't come back.
            unsafe { enter(kernel.entry, block) }
        }
    }
    Err("the firmware wouldn't let go")
}

/// Everything the kernel will read with its caches off has to be in memory.
fn clean(spans: &[(u64, u64)], bundle: u64, bundle_len: u64, block: u64, block_len: u64) {
    let line = |a: u64, n: u64| {
        let mut p = a & !63;
        while p < a + n {
            // SAFETY: cleaning a line has no effect but to write it back.
            unsafe { asm!("dc cvac, {}", in(reg) p) };
            p += 64;
        }
    };
    for &(a, n) in spans { line(a, n) }
    line(bundle, bundle_len);
    line(block, block_len);
    // SAFETY: a barrier.
    unsafe { asm!("dsb sy") };
}

/// The state 08 promises: interrupts masked, MMU and caches off, `x0` the handoff.
/// Registers only, because from the moment the MMU goes off this stack is stale.
unsafe fn enter(entry: u64, handoff: u64) -> ! {
    // SAFETY: the caller's. The code here is identity mapped, so the next
    // fetch is at the same address with the MMU off.
    unsafe {
        asm!(
            "msr daifset, #0xf",
            "mrs x9, CurrentEL",
            "cmp x9, #8",
            "b.eq 2f",
            "mrs x9, sctlr_el1",
            "bic x9, x9, #1",
            "bic x9, x9, #4",
            "bic x9, x9, #0x1000",
            "msr sctlr_el1, x9",
            "b 3f",
            "2:",
            "mrs x9, sctlr_el2",
            "bic x9, x9, #1",
            "bic x9, x9, #4",
            "bic x9, x9, #0x1000",
            "msr sctlr_el2, x9",
            "3:",
            "isb",
            "ic iallu",
            "dsb sy",
            "isb",
            "mov x0, x1",
            "br x2",
            in("x1") handoff, in("x2") entry, options(noreturn),
        )
    }
}

#[unsafe(export_name = "efi_main")]
extern "efiapi" fn efi_main(image: Handle, st: *const SystemTable) -> Status {
    // SAFETY: the firmware's arguments.
    let efi = unsafe { Efi { con: (*st).con_out, boot: (*st).boot } };
    efi.say("valance: loading\r\n");
    match load(image, st, &efi) {
        Ok(()) => OK,
        Err(why) => {
            efi.say("valance: ");
            efi.say(why);
            efi.say("\r\n");
            1
        }
    }
}

#[panic_handler]
fn panic(_: &PanicInfo) -> ! { loop { core::hint::spin_loop() } }
