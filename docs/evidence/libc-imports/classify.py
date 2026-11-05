import subprocess,re,os,json,sys,collections
RT=sys.argv[1];TC=sys.argv[2]
import glob
B={'rust':[glob.glob(RT+'/lib/librustc_driver-*.so')[0],RT+'/lib/libLLVM.so.23.1-rust-1.99.0-stable',RT+'/bin/rustc',RT+'/lib/rustlib/x86_64-unknown-linux-gnu/bin/rust-lld'],
'cargo':[RT+'/bin/cargo'],
'clang':['/usr/bin/clang-22','/usr/lib64/libclang-cpp.so.22.1','/usr/lib64/libLLVM-22.so',TC+'/bin/clang-21',TC+'/bin/lld'],
'lldb':[TC+'/bin/lldb',TC+'/lib/liblldb.so',TC+'/bin/lldb-server',TC+'/bin/lldb-dap']}
def syms(p):
    o=subprocess.run(['nm','-D','--undefined-only',os.path.realpath(p)],capture_output=True,text=True).stdout
    s=set()
    for l in o.splitlines():
        t=l.split()[-1]
        if '@GLIBC_' in t: s.add(t.split('@')[0])
    return s
S={k:set().union(*[syms(p) for p in v]) for k,v in B.items()}
CATS=[
('terminal',r'^(tc[gs]et.*|tcflush|tcdrain|tcsendbreak|tcflow|cf(get|set|make).*|isatty|ttyname.*|ctermid|grantpt|unlockpt|ptsname.*|posix_openpt|forkpty|openpty|login_tty|getpass)$'),
('debug',r'^(ptrace|process_vm_.*|personality|backtrace.*|dl_iterate_phdr|__register_frame.*|__deregister_frame.*)$'),
('dynload',r'^(dlopen|dlsym|dlclose|dlerror|dladdr1?|dlvsym|dlinfo|_dl_.*|__tls_get_addr|__cxa_thread_atexit_impl)$'),
('process',r'^(fork|vfork|_exit|_Exit|exec.*|posix_spawn.*|wait|waitpid|wait3|wait4|waitid|getpid|getppid|gettid|kill|tgkill|raise|setsid|getsid|setpgid|getpgid|getpgrp|setpgrp|system|popen|pclose|exit|abort|atexit|at_quick_exit|quick_exit|__cxa_atexit|__cxa_finalize|__libc_start_main|pidfd.*|prctl|clone.*|sched_.*|getrlimit.*|setrlimit.*|prlimit.*|getrusage|nice|getpriority|setpriority|daemon|environ|__environ|getenv|secure_getenv|setenv|unsetenv|putenv|clearenv|getauxval|__libc_single_threaded|sysconf|pathconf|fpathconf|confstr|get_nprocs.*|getloadavg|syscall)$'),
('signal',r'^(sig.*|__sigsetjmp|_setjmp|setjmp|longjmp|__longjmp_chk|pthread_sigmask|pthread_kill|alarm|pause|setitimer|getitimer)$'),
('thread',r'^(pthread_.*|sem_.*|thrd_.*|mtx_.*|cnd_.*|tss_.*|call_once)$'),
('network',r'^(socket.*|bind|listen|accept.*|connect|send.*|recv.*|getsockopt|setsockopt|getsockname|getpeername|shutdown|getaddrinfo|freeaddrinfo|gai_strerror|getnameinfo|gethost.*|getserv.*|getproto.*|inet_.*|in6addr_.*|if_.*|getifaddrs|freeifaddrs|res_.*|__res_.*|hton.*|ntoh.*)$'),
('identity',r'^(get[ug]id|gete[ug]id|set[ug]id|sete[ug]id|setres[ug]id|setgroups|getgroups|initgroups|getpw.*|setpw.*|endpw.*|getgr.*|setgr.*|endgr.*|getlogin.*|cuserid|getspnam.*|getresuid|getresgid)$'),
('memmap',r'^(mmap.*|munmap|mprotect|mremap|madvise|posix_madvise|msync|mlock.*|munlock.*|mincore|memfd_create|shm_.*|shmat|shmdt|shmget|shmctl|brk|sbrk|getpagesize|malloc_usable_size|malloc_trim|mallinfo.*)$'),
('alloc',r'^(malloc|calloc|realloc|reallocarray|free|posix_memalign|aligned_alloc|memalign|valloc)$'),
('poll',r'^(poll|ppoll|select|pselect|__fdelt_chk|epoll_.*|eventfd.*|timerfd_.*|signalfd|inotify_.*|fanotify.*|pipe|pipe2)$'),
('file',r'^(open.*|__open.*|creat.*|close|close_range|read|__read.*|write|pread.*|__pread.*|pwrite.*|readv|writev|preadv.*|pwritev.*|lseek.*|fsync|fdatasync|sync|syncfs|ftruncate.*|truncate.*|fallocate.*|posix_fallocate.*|posix_fadvise.*|sendfile.*|copy_file_range|splice|dup|dup2|dup3|fcntl.*|__fcntl.*|ioctl|flock|lockf.*|stat.*|fstat.*|lstat.*|__xstat.*|__fxstat.*|__lxstat.*|statx|statvfs.*|fstatvfs.*|statfs.*|fstatfs.*|access|faccessat|euidaccess|eaccess|chmod|fchmod.*|chown|fchown.*|lchown|utime.*|futimens|futimes.*|lutimes|umask|link.*|symlink.*|readlink.*|__readlink.*|unlink.*|rename.*|remove|mkdir.*|rmdir|mkfifo.*|mknod.*|chdir|fchdir|getcwd|__getcwd.*|get_current_dir_name|realpath|__realpath.*|chroot|mkstemp.*|mkdtemp|mkostemp.*|mktemp|tmpfile.*|tmpnam|tempnam|opendir|fdopendir|closedir|readdir.*|rewinddir|seekdir|telldir|dirfd|scandir.*|alphasort.*|nftw.*|ftw.*|fts_.*|glob.*|globfree.*|wordexp|fnmatch|getxattr|setxattr|listxattr|removexattr|fgetxattr|fsetxattr|flistxattr|fremovexattr|lgetxattr|llistxattr|getdents.*|getrandom|getentropy|arc4random.*|mount|umount.*)$'),
('time',r'^(time|clock.*|gettimeofday|settimeofday|nanosleep|usleep|sleep|timer_.*|timespec_get|localtime.*|gmtime.*|mktime|timegm|timelocal|strftime.*|__strftime.*|strptime|ctime.*|asctime.*|tzset|tzname|timezone|daylight|__tzname|__timezone|__daylight|difftime|utimes)$'),
('stdio',r'^(f?printf|v?f?printf|v?s?n?printf|vdprintf|dprintf|asprintf|vasprintf|__.*printf.*|.*scanf.*|__isoc.*scanf|fopen.*|fdopen|freopen.*|fclose|fflush.*|fread.*|__fread.*|fwrite.*|fgets.*|__fgets.*|fputs.*|fputc.*|fgetc.*|getc.*|putc.*|getchar.*|putchar.*|puts|ungetc|ungetwc|getline|getdelim|__getdelim|fseek.*|ftell.*|rewind|fileno.*|feof.*|ferror.*|clearerr.*|setbuf.*|setvbuf|setlinebuf|stdin|stdout|stderr|perror|fmemopen|open_memstream|flockfile|funlockfile|ftrylockfile|fwide|__overflow|__uflow|__underflow|__.*_chk$)$'),
('locale',r'^(setlocale|localeconv|newlocale|freelocale|uselocale|duplocale|nl_langinfo.*|__ctype.*|__newlocale|__freelocale|__uselocale|__duplocale|__nl_langinfo.*|.*_l|iconv.*|catopen|catgets|catclose|gettext|dgettext|dcgettext|ngettext|textdomain|bindtextdomain|bind_textdomain_codeset|__dcgettext|mb.*|wc.*|btowc|wctob|towlower|towupper|tolower|toupper|isw.*|is(alnum|alpha|blank|cntrl|digit|graph|lower|print|punct|space|upper|xdigit)|__mb.*|__wc.*|wmem.*|__wmem.*|__strcoll.*|strcoll|strxfrm|__strxfrm.*)$'),
('error',r'^(__errno_location|strerror.*|__xpg_strerror_r|error|errx?|warnx?|__assert_fail|__assert|__stack_chk_fail|__fortify_fail|__explicit_bzero_chk|openlog|syslog|__syslog_chk|vsyslog|closelog|getopt.*|optarg|opterr|optind|optopt)$'),
('string',r'^(mem.*|__mem.*|__rawmem.*|str.*|__str.*|stp.*|__stp.*|bcmp|bcopy|bzero|explicit_bzero|ffs.*|index|rindex|qsort.*|bsearch|abs|labs|llabs|div|ldiv|lldiv|rand.*|srand.*|lrand48|drand48|srand48|mrand48|atoi|atol|atoll|atof|__isoc23_.*|__isoc99_.*|lfind|lsearch|hcreate.*|hsearch.*|hdestroy.*|tsearch|tfind|tdelete|twalk|insque|remque|basename|dirname|__xpg_basename|a64l|l64a|getsubopt)$'),
('math',r'^(.*(sin|cos|tan|exp|log|pow|sqrt|cbrt|floor|ceil|round|trunc|rint|fmod|fabs|hypot|ldexp|frexp|modf|copysign|nextafter|fma|erf|gamma|remainder|scalbn|logb|fdim|fmax|fmin|lrint|llrint|lround|llround|nan|isnan|isinf|finite|signbit|fpclassify)[fl]?(f32|f64|f128)?|__.*(isnan|isinf|finite|signbit|fpclassify).*|fe[gs]et.*|fe(clear|raise|test|update|hold).*)$'),
]
CATS=[(n,re.compile(r)) for n,r in CATS]
def cat(s):
    for n,r in CATS:
        if r.match(s): return n
    return 'other'
allsyms=set().union(*S.values())
rows=collections.defaultdict(lambda: collections.Counter())
bycat=collections.defaultdict(set)
for s in allsyms:
    c=cat(s);bycat[c].add(s)
    for k in S:
        if s in S[k]: rows[c][k]+=1
    rows[c]['all']+=1
order=['alloc','string','math','locale','stdio','error','file','memmap','poll','time','thread','process','signal','dynload','network','identity','terminal','debug','other']
print('category rust cargo clang lldb union')
for c in order:
    r=rows[c];print(c,r['rust'],r['cargo'],r['clang'],r['lldb'],r['all'])
print('TOTAL',*[len(S[k]) for k in('rust','cargo','clang','lldb')],len(allsyms))
comp=S['rust']|S['clang']
print('compile-only (rust+clang, no cargo, no lldb):',len(comp))
print('with cargo:',len(comp|S['cargo']))
print()
for c in ['terminal','debug','dynload','signal','process','network','identity','poll','memmap','other']:
    print('##',c,' '.join(sorted(bycat[c]))[:1800]);print()
json.dump({'bins':B,'per_tool':{k:sorted(v) for k,v in S.items()},'by_category':{k:sorted(v) for k,v in bycat.items()}},open('libc-imports.json','w'),indent=0)
# who uses terminal
print('## terminal by tool')
for k in S: print(k,' '.join(sorted(s for s in S[k] if cat(s)=='terminal')))
print('## fork-ish by tool')
for k in S: print(k,' '.join(sorted(s for s in S[k] if s in('fork','vfork','posix_spawn','posix_spawnp','execv','execve','execvp','execvpe','clone','clone3','system','popen','pidfd_open','pidfd_spawnp','pidfd_getpid'))))
print('## ioctl/fcntl by tool')
for k in S: print(k,' '.join(sorted(s for s in S[k] if s in('ioctl','fcntl','fcntl64','__fcntl64','dlopen','mprotect','mmap','mmap64','sigaction','sigaltstack','poll','ppoll','epoll_create1','socket','getaddrinfo','getpwuid_r','getpwnam_r'))))
