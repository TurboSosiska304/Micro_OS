# Micro OS — gdb hunt for the SMP reboot corruption.
#
# Use with the SMP build and a QEMU that does NOT reset on guest reset:
#
#   qemu-system-x86_64 -kernel build-x86-smp/loader32.elf \
#     -initrd build-x86-smp/microos64.bin -m 256 -smp 8 -nographic \
#     -no-reboot -drive file=build-x86/programs.img,format=raw,if=ide,index=0,cache=writeback \
#     -S -gdb tcp::12359
#
#   gdb -x tools/reboot_smp_watch.gdb build-x86-smp/microos64
#
# Scenario: boot to prompt, type `reboot`, wait. If the guest resets with
# -no-reboot QEMU exits (good reset). If it faults or jumps, gdb stops.
# After the run: `tail -64 /tmp/opencode/reboot_smp_watch.log`.

set pagination off
set confirm off
set logging file /tmp/opencode/reboot_smp_watch.log
set logging overwrite on
set logging on

target remote :12359

# Symbols (build-x86-smp, 70d1bfa0 + fix/reboot).
# kmain                         0xffffffff80074da0
# kmain tail task_create setup  0xffffffff800750f0
# kmain tail smp_log_bringup    0xffffffff80075113
# stack_bottom                  0xffffffff8010b8b0
# stack_top                     0xffffffff8011b8b0
# g_checked_in                  0xffffffff800e42c8
# g_failures                    0xffffffff8036a194
# g_smp_init_done               0xffffffff8036a190
# g_released                    0xffffffff8036a1e0
# g_trampoline_ok               0xffffffff8036a208
# g_trampoline_source           0xffffffff8036a20c
# g_ap_bringup                  0xffffffff8036d4a0

define dump_reboot_state
  echo \n=== reboot watch ===\n
  printf "RIP=%p RSP=%p RBP=%p\n", $rip, $rsp, $rbp
  info registers rip rsp rbp rax rbx rcx rdx rsi rdi r8 r9 r10 r11 r12 r13 r14 r15 cs ss cr2
  bt 24
  echo \n--- smp globals ---\n
  printf "g_checked_in=%u\n", *(unsigned int*)0xffffffff800e42c8
  printf "g_failures=%u\n", *(unsigned int*)0xffffffff8036a194
  printf "g_smp_init_done=%u\n", *(unsigned char*)0xffffffff8036a190
  printf "g_released=%u\n", *(unsigned char*)0xffffffff8036a1e0
  printf "g_trampoline_ok=%u\n", *(unsigned char*)0xffffffff8036a208
  printf "g_trampoline_source=%u\n", *(unsigned int*)0xffffffff8036a20c
  echo \n--- g_ap_bringup[0..7] (apic_id phase waited elapsed ok) ---\n
  set $i = 0
  while $i < 8
    set $r = (unsigned char*)0xffffffff8036d4a0 + $i * 40
    printf "cpu%u apic=0x%x phase=%u waited=%u elapsed=%u ok=%u\n", $i, *(unsigned int*)($r+8), *(unsigned int*)($r+16), *(unsigned int*)($r+20), *(unsigned int*)($r+24), *(unsigned char*)($r+28)
    set $i = $i + 1
  end
  echo \n--- stack top window ---\n
  x/32gx $rsp
end

# Stop on any re-entry into kmain (should be once at boot).
break *0xffffffff80074da0
commands
  silent
  printf "\n[HIT kmain] cpu? rip=%p rsp=%p\n", $rip, $rsp
  dump_reboot_state
  continue
end

# The tail that was re-entered during the corruption: task_create("init"...)
break *0xffffffff800750f0
commands
  silent
  printf "\n[HIT kmain tail task_create] rip=%p rsp=%p\n", $rip, $rsp
  dump_reboot_state
  continue
end

# smp_log_bringup replay called from kmain tail.
break *0xffffffff80075113
commands
  silent
  printf "\n[HIT kmain tail smp_log_bringup] rip=%p rsp=%p\n", $rip, $rsp
  dump_reboot_state
  continue
end

# Hardware watchpoints on top boot-stack slots. The observed bad jump had
# RSP=0xffffffff8011b7c0; watch the slots around it. Adjust if RSP differs.
watch *(unsigned long long*)0xffffffff8011b7b8
commands
  silent
  printf "\n[WATCH boot stack 0x8011b7b8] old/new at watchpoint, rip=%p rsp=%p\n", $rip, $rsp
  bt 24
  continue
end
watch *(unsigned long long*)0xffffffff8011b7c0
commands
  silent
  printf "\n[WATCH boot stack 0x8011b7c0] rip=%p rsp=%p\n", $rip, $rsp
  bt 24
  continue
end
watch *(unsigned long long*)0xffffffff8011b7c8
commands
  silent
  printf "\n[WATCH boot stack 0x8011b7c8] rip=%p rsp=%p\n", $rip, $rsp
  bt 24
  continue
end
watch *(unsigned long long*)0xffffffff8011b7d0
commands
  silent
  printf "\n[WATCH boot stack 0x8011b7d0] rip=%p rsp=%p\n", $rip, $rsp
  bt 24
  continue
end

# Stop on page fault / triple-fault-ish exits visible to gdb.
catch signal SIGSEGV
commands
  silent
  printf "\n[SIGSEGV] rip=%p rsp=%p cr2=%p\n", $rip, $rsp, $cr2
  dump_reboot_state
end

echo \nReady. Continue boot, type 'reboot' at microos> prompt.\n
continue
