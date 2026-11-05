import json,subprocess,os,sys,shutil,tempfile
TARGET=sys.argv[1]; OUT=sys.argv[2]
# (crate, default-features?, features) ; resolves metadata only: no build scripts, no crate code run
C=[("smoltcp",False,["proto-ipv4","proto-ipv6","socket-tcp","socket-udp","medium-ethernet"]),
("smoltcp",True,[]),
("rustls",False,["ring","std"]),("rustls",True,[]),("rustls-rustcrypto",True,[]),
("ring",True,[]),("aws-lc-rs",True,[]),
("sha2",False,[]),("blake3",False,[]),("chacha20poly1305",False,[]),("aes-gcm",False,[]),("ed25519-dalek",False,[]),("x25519-dalek",False,[]),("ml-kem",False,[]),
("quinn-proto",False,["rustls-ring"]),("quiche",True,[]),("h2",True,[]),("httparse",False,[]),("hickory-proto",False,[]),
("snow",False,["default-resolver"]),("boringtun",False,[]),
("lz4_flex",False,[]),("zstd",False,[]),("ruzstd",False,[]),("miniz_oxide",False,[]),
("fontdue",False,[]),("ab_glyph",False,[]),("ttf-parser",False,[]),("rustybuzz",False,[]),("swash",False,[]),("skrifa",False,[]),("cosmic-text",False,[]),
("tiny-skia",False,[]),("vello",True,[]),("vello_cpu",False,[]),("lyon",False,[]),("zeno",False,[]),("wgpu",True,[]),("ash",False,[]),("naga",False,[]),
("png",False,[]),("zune-jpeg",False,[]),("image",False,[]),
("accesskit",False,[]),("unicode-segmentation",False,[]),("unicode-bidi",False,[]),("icu_segmenter",False,[]),
("winit",True,[]),("egui",False,[]),("slint",True,[]),("iced",True,[]),
("serde",False,[]),("postcard",False,[]),("zerocopy",False,[]),("bitflags",False,[]),("heapless",False,[]),("hashbrown",False,[]),("spin",False,[]),
("gimli",False,["read"]),("object",False,["read_core","elf"]),("addr2line",False,[]),("elf",False,[]),
("cranelift-codegen",True,[]),("wasmtime",False,[]),("wasmi",False,[]),
("tokio",True,[]),("embassy-executor",False,[]),("mio",False,[]),("async-task",False,[]),("rustix",False,[]),("libc",False,[]),("nix",False,[]),
("rubato",False,[]),("symphonia",False,[]),("opus",True,[]),("cpal",False,[]),
("sqlite",True,[]),("redb",False,[]),("sled",False,[]),("rusqlite",True,[]),
("ext4-view",False,[]),("fatfs",False,[]),("gpt",False,[]),
("uefi",False,[]),("acpi",False,[]),("aml",False,[]),("fdt",False,[]),("virtio-drivers",False,[]),("nvme",False,[]),("xhci",False,[]),("usb-device",False,[])]
rows=[]
for name,df,feats in C:
    d=tempfile.mkdtemp(dir='.')
    os.makedirs(d+'/src');open(d+'/src/lib.rs','w').close()
    f=','.join('"%s"'%x for x in feats)
    open(d+'/Cargo.toml','w').write(f'[package]\nname="probe"\nversion="0.0.0"\nedition="2021"\n[dependencies]\n{name}={{version="*",default-features={"true" if df else "false"},features=[{f}]}}\n')
    r=subprocess.run(['cargo','tree','--manifest-path',d+'/Cargo.toml','-e','normal,build','--prefix','depth','--target',TARGET],capture_output=True,text=True)
    if r.returncode!=0:
        r2=subprocess.run(['cargo','tree','--manifest-path',d+'/Cargo.toml','-e','normal,build','--prefix','depth'],capture_output=True,text=True); r=r2; tgt='host'
    else: tgt=TARGET
    if r.returncode!=0:
        rows.append((name,df,feats,'ERR',r.stderr.strip().splitlines()[-1][:70] if r.stderr else '')); shutil.rmtree(d); continue
    pk=set();depth=0;ver=''
    for l in r.stdout.splitlines():
        l=l.strip()
        i=0
        while i<len(l) and l[i].isdigit(): i+=1
        if not i: continue
        dep=int(l[:i]);p=l[i:].split()
        if len(p)<2 or p[0]=='probe': continue
        if p[0]==name and not ver: ver=p[1]
        pk.add((p[0],p[1]));depth=max(depth,dep-1)
    sysc=[n for n,_ in pk if n.endswith('-sys') or n in('cc','cmake','bindgen')]
    rows.append((name,df,feats,ver,len(pk)-1,depth,tgt,','.join(sorted(set(sysc)))))
    shutil.rmtree(d)
with open(OUT,'w') as o:
    o.write('crate\tversion\tdefault\tfeatures\ttransitive_deps\tmax_depth\ttarget\tnative\n')
    for r in rows:
        if r[3]=='ERR': o.write(f'{r[0]}\tERR\t{r[1]}\t{",".join(r[2])}\t\t\t\t{r[4]}\n')
        else: o.write(f'{r[0]}\t{r[3]}\t{r[1]}\t{",".join(r[2])}\t{r[4]}\t{r[5]}\t{r[6]}\t{r[7]}\n')
