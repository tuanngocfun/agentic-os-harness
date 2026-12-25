#!/usr/bin/env bash
set -eu

ROOT="$(cd "$(dirname "$0")/../../../.." && pwd)"
cd "$ROOT"
REPO_ROOT="$(cd "$ROOT/.." && pwd)"

failures=0

fail() {
  echo "[FAIL] $*"
  failures=$((failures + 1))
}

pass() {
  echo "[PASS] $*"
}

require_file() {
  [ -f "$1" ] && pass "$1 exists" || fail "$1 missing"
}

require_grep() {
  pattern="$1"
  file="$2"
  if grep -Eq "$pattern" "$file"; then
    pass "$file contains $pattern"
  else
    fail "$file missing $pattern"
  fi
}

require_file "AGENTS.md"
require_file "llms.txt"
require_file "06-validation/README.md"
require_file "09-safety-and-security/README.md"
require_file "red-team/README.md"
require_file "red-team/ATTACK_CATALOG.md"
require_file "blue-team/README.md"
require_file "blue-team/CURRENT_FINDINGS.md"
require_file "blue-team/PATCH_PLAYBOOKS.md"
require_file "12-git-change-management/README.md"
require_file "13-agent-routing-and-risk/README.md"
require_file "14-meta-loop/README.md"
require_file "harness_profile.yaml"
require_file ".agent/skills/compile-and-run/SKILL.md"
require_file ".agent/skills/compile-and-run/scripts/boot_test.sh"
require_file ".agent/skills/regression-validation/SKILL.md"
require_file ".agent/skills/regression-validation/scripts/check_harness_contract.sh"
require_file ".agent/skills/git-change-management/SKILL.md"
require_file ".agent/skills/git-change-management/scripts/git_preflight.sh"
require_file "../scripts/boot_test.sh"
require_file "../scripts/shell_test.sh"
require_file "../scripts/syscall_test.sh"
require_file "../scripts/exception_test.sh"
require_file "../scripts/scheduler_test.sh"
require_file "../scripts/paging_test.sh"
require_file "../scripts/memory_test.sh"
require_file "../scripts/usermode_test.sh"
require_file "../scripts/timer_test.sh"
require_file "../scripts/timer_preemption_test.sh"
require_file "../scripts/allocator_test.sh"
require_file "../scripts/address_space_test.sh"
require_file "../scripts/syscall_negative_test.sh"
require_file "../scripts/syscall_file_test.sh"
require_file "../scripts/elf_loader_test.sh"
require_file "../scripts/process_lifecycle_test.sh"
require_file "../scripts/process_fd_test.sh"
require_file "../scripts/e820_test.sh"
require_file "../scripts/ramdisk_test.sh"
require_file "../scripts/vfs_test.sh"
require_file "../scripts/scheduler_safety_test.sh"
require_file "../scripts/red_team_test.sh"
require_file "../scripts/marker_surface_test.sh"
require_file "../scripts/exec_args_test.sh"
require_file "../scripts/vm_test.sh"
require_file "../scripts/qemu_runtime.sh"
require_file "../scripts/qemu_runtime_preflight_test.sh"
require_file "../scripts/static_analysis_test.sh"
require_file "../scripts/tooling_red_team_test.sh"
require_file "../.vscode/c_cpp_properties.json"
require_file "../agentic-os.code-workspace"
require_file "../scripts/shell_io_test.sh"
require_file "../boot/stage2.asm"
require_file "../scripts/userland_test.sh"
require_file "../scripts/userland_driver.py"
require_file "../tools/simplefs.py"
require_file "../user/usertests.c"
require_file "../.oss-scanner/Dockerfile"
require_file "../.oss-scanner/threat_model.md"

require_grep 'AGENTS[.]md' "llms.txt"
require_grep '06-validation/README[.]md' "llms.txt"
require_grep '09-safety-and-security/README[.]md' "llms.txt"
require_grep 'red-team/README[.]md' "llms.txt"
require_grep 'blue-team/README[.]md' "llms.txt"
require_grep '12-git-change-management/README[.]md' "llms.txt"
require_grep '13-agent-routing-and-risk/README[.]md' "llms.txt"
require_grep '14-meta-loop/README[.]md' "llms.txt"
require_grep 'harness_profile[.]yaml' "llms.txt"
require_grep '[.]agent/skills/compile-and-run/SKILL[.]md' "llms.txt"
require_grep '[.]agent/skills/git-change-management/SKILL[.]md' "llms.txt"
require_grep 'git_preflight[.]sh' "06-validation/README.md"
require_grep 'explicit user request' "12-git-change-management/README.md"
require_grep 'Stage explicit file paths only|stage explicit file paths only' "12-git-change-management/README.md"
require_grep 'qemu exited before timeout' ".agent/skills/compile-and-run/scripts/boot_test.sh"
require_grep 'KERNEL_DEFINES_STAMP' "$REPO_ROOT/Makefile"
require_grep 'kernel_defines[.]stamp' "$REPO_ROOT/Makefile"
require_grep 'FORCE' "$REPO_ROOT/Makefile"
require_grep 'test-deep:.*test-userland' "$REPO_ROOT/Makefile"
require_grep 'userland:[[:space:]]*"claimable_with_userland_end_to_end_test"' "harness_profile.yaml"
require_grep 'persistent_storage:[[:space:]]*"claimable_across_clean_reboot_with_userland_end_to_end_test"' "harness_profile.yaml"
for finding in RT-USER-001 RT-USER-002 RT-USER-003 RT-FS-003; do
  require_grep "$finding" "harness_profile.yaml"
  require_grep "$finding" "red-team/ATTACK_CATALOG.md"
  require_grep "$finding" "blue-team/CURRENT_FINDINGS.md"
  require_grep "$finding" "blue-team/PATCH_PLAYBOOKS.md"
done
require_grep 'stage2_reserved_sectors:[[:space:]]*32' "harness_profile.yaml"
require_grep 'kernel_lba_start:[[:space:]]*33' "harness_profile.yaml"
require_grep 'loader:[[:space:]]*"stage2_lba_loader"' "harness_profile.yaml"
require_grep 'status_last_verified:[[:space:]]*"2026-06-21"' "harness_profile.yaml"
require_grep 'scope_limits:' "harness_profile.yaml"
require_grep 'broad_safety_proven:[[:space:]]*false' "harness_profile.yaml"
require_grep 'production_ready:[[:space:]]*false' "harness_profile.yaml"
require_grep 'STAGE2_LOAD_SECTORS' "$REPO_ROOT/boot/boot.asm"
require_grep 'KERNEL_LBA_START' "$REPO_ROOT/boot/stage2.asm"
require_grep 'STAGE2_OK' "$REPO_ROOT/boot/stage2.asm"
require_grep 'project_phase:[[:space:]]*"boot_to_shell_proven_stage2_preemptive_memory_ramdisk_vfs_simplefs_file_syscalls_elf_loader_process_lifecycle_per_process_fds_marker_trust_exec_args_red_blue_qemu_evidence_cow_demand_guard_vm"' "harness_profile.yaml"
require_grep 'format_policy:' "harness_profile.yaml"
require_grep 'runtime_evidence:[[:space:]]*"jsonl"' "harness_profile.yaml"
require_grep 'security_posture:' "harness_profile.yaml"
require_grep 'claim:[[:space:]]*"known_red_team_attacks_blocked_security_not_complete"' "harness_profile.yaml"
require_grep 'mode:[[:space:]]*"red_blue_regression_blocking"' "harness_profile.yaml"
require_grep 'adversarial_gates:' "harness_profile.yaml"
require_grep 'make test-red-team' "harness_profile.yaml"
require_grep 'make test-blue-team' "harness_profile.yaml"
require_grep 'claim_status:' "harness_profile.yaml"
require_grep 'bootloader:[[:space:]]*"claimable_with_stage2_make_test"' "harness_profile.yaml"
require_grep 'STAGE2_BIN' "$REPO_ROOT/Makefile"
require_grep 'STAGE2_RESERVED_SECTORS[[:space:]]*=[[:space:]]*32' "$REPO_ROOT/Makefile"
require_grep 'KERNEL_LBA_START[[:space:]]*=[[:space:]]*33' "$REPO_ROOT/Makefile"
require_grep 'stage2[.]bin' "$REPO_ROOT/scripts/boot_test.sh"
require_grep 'STAGE2_OK' "$REPO_ROOT/scripts/boot_test.sh"
require_grep 'stage2[.]bin' ".agent/skills/compile-and-run/SKILL.md"
require_grep 'kernel must begin at LBA 33' ".agent/skills/compile-and-run/SKILL.md"
require_grep 'STAGE2_OK' ".agent/skills/compile-and-run/SKILL.md"
require_grep 'stage2[.]bin' ".agent/skills/compile-and-run/scripts/boot_test.sh"
require_grep 'image_layout' ".agent/skills/compile-and-run/scripts/boot_test.sh"
require_grep 'for marker in STAGE2_OK BOOT_OK KERNEL_INIT_OK SHELL_READY' ".agent/skills/compile-and-run/scripts/boot_test.sh"
if grep -q 'phase1_chs_limit' ".agent/skills/compile-and-run/scripts/boot_test.sh"; then
  fail "compile-and-run evidence still uses retired phase-1 CHS schema"
else
  pass "compile-and-run evidence uses current stage-2 image schema"
fi
if grep -q 'ENABLE_SYSCALL_ABI_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-syscall' "$REPO_ROOT/Makefile" && grep -q 'SYSCALL_ABI_OK:ARGS_OK' "$REPO_ROOT/scripts/syscall_test.sh"; then
  if grep -q 'ENABLE_SYSCALL_NEGATIVE_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'SYS_TEST_MARKER' "$REPO_ROOT/include/syscall.h" && grep -q 'test-syscall-negative' "$REPO_ROOT/Makefile" && grep -q 'SYSCALL_UNMAPPED_POINTER_OK' "$REPO_ROOT/scripts/syscall_negative_test.sh"; then
    if grep -q 'ENABLE_SYSCALL_FILE_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'SYS_OPEN' "$REPO_ROOT/include/syscall.h" && grep -q 'test-syscall-file' "$REPO_ROOT/Makefile" && grep -q 'SYSCALL_FILE_OK' "$REPO_ROOT/scripts/syscall_file_test.sh"; then
      require_grep 'syscall:[[:space:]]*"claimable_with_syscall_ring3_negative_and_file_io_tests"' "harness_profile.yaml"
      require_grep 'test-deep:.*test-syscall-negative.*test-syscall-file' "$REPO_ROOT/Makefile"
    else
      require_grep 'syscall:[[:space:]]*"claimable_with_syscall_and_ring3_negative_path_tests"' "harness_profile.yaml"
      require_grep 'test-deep:.*test-syscall-negative' "$REPO_ROOT/Makefile"
    fi
  else
    require_grep 'syscall:[[:space:]]*"claimable_with_syscall_test"' "harness_profile.yaml"
  fi
else
  require_grep 'syscall:[[:space:]]*"not_claimable_syscall_abi_unproven"' "harness_profile.yaml"
fi
if grep -q 'ENABLE_EXCEPTION_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-exception' "$REPO_ROOT/Makefile" && grep -q 'KERNEL_PANIC:0x00000006:0x00000000' "$REPO_ROOT/scripts/exception_test.sh"; then
  require_grep 'exception_panic:[[:space:]]*"claimable_with_exception_test_suite"' "harness_profile.yaml"
  require_grep 'test-deep:.*test-exception-div0.*test-exception-gpf.*test-exception-pagefault' "$REPO_ROOT/Makefile"
fi
if grep -q 'ENABLE_SCHEDULER_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-scheduler' "$REPO_ROOT/Makefile" && grep -q 'SCHED_QUEUE_OK' "$REPO_ROOT/scripts/scheduler_test.sh"; then
  if grep -q 'ENABLE_TIMER_PREEMPTION_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-timer-preemption' "$REPO_ROOT/Makefile" && grep -q 'PREEMPT_OK' "$REPO_ROOT/scripts/timer_preemption_test.sh"; then
    if grep -q 'ENABLE_SCHEDULER_SAFETY_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'scheduler_set_priority' "$REPO_ROOT/kernel/scheduler.c" && grep -q 'test-scheduler-safety' "$REPO_ROOT/Makefile" && grep -q 'SCHED_SAFETY_OK' "$REPO_ROOT/scripts/scheduler_safety_test.sh"; then
      require_grep 'scheduler:[[:space:]]*"claimable_with_scheduler_preemption_priority_fairness_tests"' "harness_profile.yaml"
      require_grep 'test-deep:.*test-scheduler.*test-timer-preemption.*test-scheduler-safety' "$REPO_ROOT/Makefile"
    else
      require_grep 'scheduler:[[:space:]]*"claimable_with_scheduler_explicit_context_switch_and_timer_preemption_tests"' "harness_profile.yaml"
      require_grep 'test-deep:.*test-scheduler.*test-timer-preemption' "$REPO_ROOT/Makefile"
    fi
  elif grep -q 'SCHED_A' "$REPO_ROOT/scripts/scheduler_test.sh" && grep -q 'SCHED_B' "$REPO_ROOT/scripts/scheduler_test.sh" && grep -q 'SCHED_CONTEXT_OK' "$REPO_ROOT/scripts/scheduler_test.sh"; then
    require_grep 'scheduler:[[:space:]]*"claimable_with_scheduler_explicit_context_switch_test"' "harness_profile.yaml"
    require_grep 'test-deep:.*test-scheduler' "$REPO_ROOT/Makefile"
  else
    require_grep 'scheduler:[[:space:]]*"partial_claimable_queue_rotation_test"' "harness_profile.yaml"
  fi
else
  require_grep 'scheduler:[[:space:]]*"not_claimable_no_timer_driven_context_switch"' "harness_profile.yaml"
fi
if grep -q 'ENABLE_PAGING_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-paging' "$REPO_ROOT/Makefile" && grep -q 'PAGING_UNMAP_OK' "$REPO_ROOT/scripts/paging_test.sh"; then
  if grep -q 'ENABLE_ADDRESS_SPACE_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-address-space' "$REPO_ROOT/Makefile" && grep -q 'ADDRSPACE_ISOLATION_OK' "$REPO_ROOT/scripts/address_space_test.sh"; then
    require_grep 'paging:[[:space:]]*"claimable_with_map_fault_user_supervisor_and_address_space_tests"' "harness_profile.yaml"
    require_grep 'test-deep:.*test-address-space' "$REPO_ROOT/Makefile"
  elif grep -q 'PAGING_USER_SUPERVISOR_FAULT_OK' "$REPO_ROOT/scripts/usermode_test.sh" && grep -q 'test-usermode' "$REPO_ROOT/Makefile"; then
    require_grep 'paging:[[:space:]]*"partial_claimable_map_unmap_permission_fault_invalidation_user_supervisor_test"' "harness_profile.yaml"
    require_grep 'test-deep:.*test-usermode' "$REPO_ROOT/Makefile"
  elif grep -q 'PAGING_WRITE_FAULT_OK' "$REPO_ROOT/scripts/paging_test.sh" && grep -q 'PAGING_UNMAP_FAULT_OK' "$REPO_ROOT/scripts/paging_test.sh" && grep -q '0x00010000' "$REPO_ROOT/kernel/paging.c"; then
    require_grep 'paging:[[:space:]]*"partial_claimable_map_unmap_permission_fault_invalidation_test"' "harness_profile.yaml"
  elif grep -q 'PAGING_PERM_OK' "$REPO_ROOT/scripts/paging_test.sh"; then
    require_grep 'paging:[[:space:]]*"partial_claimable_map_unmap_permission_bookkeeping_test"' "harness_profile.yaml"
  else
    require_grep 'paging:[[:space:]]*"partial_claimable_map_unmap_bookkeeping_test"' "harness_profile.yaml"
  fi
fi
if grep -q 'ENABLE_VM_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-vm' "$REPO_ROOT/Makefile" && grep -q 'VM_OK' "$REPO_ROOT/scripts/vm_test.sh"; then
  require_grep 'virtual_memory:[[:space:]]*"claimable_with_cow_demand_guard_and_rollback_runtime_test"' "harness_profile.yaml"
  require_grep 'test-deep:.*test-vm' "$REPO_ROOT/Makefile"
  require_grep 'PAGE_COW' "$REPO_ROOT/include/paging.h"
  require_grep 'paging_resolve_cow_fault' "$REPO_ROOT/kernel/paging.c"
  require_grep 'frame_retain' "$REPO_ROOT/kernel/frame.c"
  require_grep 'frame_release' "$REPO_ROOT/kernel/frame.c"
  require_grep 'vm_handle_page_fault' "$REPO_ROOT/kernel/vm.c"
  require_grep 'VM_COW_SHARED_OK' "$REPO_ROOT/scripts/vm_test.sh"
  require_grep 'VM_COW_SPLIT_OK' "$REPO_ROOT/scripts/vm_test.sh"
  require_grep 'VM_DEMAND_ZERO_OK' "$REPO_ROOT/scripts/vm_test.sh"
  require_grep 'VM_GUARD_TERMINATION_OK' "$REPO_ROOT/scripts/vm_test.sh"
  require_grep 'VM_FRAME_ACCOUNTING_OK' "$REPO_ROOT/scripts/vm_test.sh"
  require_grep 'VM_CLONE_ROLLBACK_OK' "$REPO_ROOT/scripts/vm_test.sh"
  require_grep 'VM_COW_OOM_ROLLBACK_OK' "$REPO_ROOT/scripts/vm_test.sh"
  require_grep 'VM_DEMAND_OOM_ROLLBACK_OK' "$REPO_ROOT/scripts/vm_test.sh"
else
  require_grep 'virtual_memory:[[:space:]]*"not_claimable_vm_runtime_unproven"' "harness_profile.yaml"
fi
if grep -q 'ENABLE_TIMER_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-timer' "$REPO_ROOT/Makefile" && grep -q 'TIMER_TICKS_OK' "$REPO_ROOT/scripts/timer_test.sh"; then
  require_grep 'timer_ticks:[[:space:]]*"claimable_with_timer_test"' "harness_profile.yaml"
  require_grep 'test-deep:.*test-timer' "$REPO_ROOT/Makefile"
fi
if grep -q 'ENABLE_MEMORY_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-memory' "$REPO_ROOT/Makefile" && grep -q 'MEMORY_DETECT_OK' "$REPO_ROOT/scripts/memory_test.sh"; then
  if grep -q 'ENABLE_E820_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-e820-frame' "$REPO_ROOT/Makefile" && grep -q 'E820_FRAME_OK' "$REPO_ROOT/scripts/e820_test.sh"; then
    require_grep 'memory_info:[[:space:]]*"claimable_with_e820_memory_detection_test"' "harness_profile.yaml"
    require_grep 'frame_allocator:[[:space:]]*"claimable_with_e820_frame_lifecycle_test"' "harness_profile.yaml"
    require_grep 'test-deep:.*test-e820-frame' "$REPO_ROOT/Makefile"
  else
    require_grep 'memory_info:[[:space:]]*"claimable_with_memory_detection_test"' "harness_profile.yaml"
  fi
  require_grep 'test-deep:.*test-memory' "$REPO_ROOT/Makefile"
else
  require_grep 'memory_info:[[:space:]]*"stubbed_not_claimable"' "harness_profile.yaml"
fi
if grep -q 'ENABLE_ALLOCATOR_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-allocator' "$REPO_ROOT/Makefile" && grep -q 'ALLOCATOR_OK' "$REPO_ROOT/scripts/allocator_test.sh"; then
  require_grep 'allocator:[[:space:]]*"claimable_with_allocator_runtime_test"' "harness_profile.yaml"
  require_grep 'test-deep:.*test-allocator' "$REPO_ROOT/Makefile"
else
  require_grep 'allocator:[[:space:]]*"not_claimable_allocator_unproven"' "harness_profile.yaml"
fi
if grep -q 'ENABLE_RAMDISK_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-ramdisk' "$REPO_ROOT/Makefile" && grep -q 'RAMDISK_OK' "$REPO_ROOT/scripts/ramdisk_test.sh"; then
  require_grep 'block_device:[[:space:]]*"claimable_with_ramdisk_runtime_test"' "harness_profile.yaml"
  require_grep 'test-deep:.*test-ramdisk' "$REPO_ROOT/Makefile"
else
  require_grep 'block_device:[[:space:]]*"not_started"' "harness_profile.yaml"
fi
if grep -q 'ENABLE_VFS_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-vfs' "$REPO_ROOT/Makefile" && grep -q 'VFS_OK' "$REPO_ROOT/scripts/vfs_test.sh"; then
  require_grep 'filesystem:[[:space:]]*"claimable_with_vfs_simplefs_runtime_test"' "harness_profile.yaml"
  require_grep 'test-deep:.*test-vfs' "$REPO_ROOT/Makefile"
else
  require_grep 'filesystem:[[:space:]]*"not_started"' "harness_profile.yaml"
fi
if grep -q 'ENABLE_ELF_LOADER_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-elf-loader' "$REPO_ROOT/Makefile" && grep -q 'ELF_PREP_OK' "$REPO_ROOT/scripts/elf_loader_test.sh"; then
  require_grep 'elf_loader:[[:space:]]*"claimable_with_vfs_elf_loader_prep_test"' "harness_profile.yaml"
  require_grep 'test-deep:.*test-syscall-file.*test-elf-loader' "$REPO_ROOT/Makefile"
else
  require_grep 'elf_loader:[[:space:]]*"not_started"' "harness_profile.yaml"
fi
if grep -q 'ENABLE_USERMODE_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-usermode' "$REPO_ROOT/Makefile" && grep -q 'USERMODE_RING3_OK' "$REPO_ROOT/scripts/usermode_test.sh" && rg -q 'enter_user_mode|switch_to_usermode' "$REPO_ROOT/kernel" "$REPO_ROOT/include" 2>/dev/null; then
  require_grep 'user_mode:[[:space:]]*"claimable_with_usermode_ring3_test"' "harness_profile.yaml"
  if grep -q 'ENABLE_PROCESS_LIFECYCLE_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-process-lifecycle' "$REPO_ROOT/Makefile" && grep -q 'LIFECYCLE_OK' "$REPO_ROOT/scripts/process_lifecycle_test.sh"; then
    if grep -q 'ENABLE_PROCESS_FD_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-process-fd' "$REPO_ROOT/Makefile" && grep -q 'PROCESS_FD_OK' "$REPO_ROOT/scripts/process_fd_test.sh"; then
      require_grep 'process:[[:space:]]*"claimable_with_ring3_fork_wait_exit_reap_transactional_exec_argv_envp_and_per_process_fd_tests"' "harness_profile.yaml"
      require_grep 'test-deep:.*test-process-lifecycle.*test-process-fd' "$REPO_ROOT/Makefile"
      require_grep 'process_fd_inherit' "$REPO_ROOT/kernel/process.c"
      require_grep 'process_fd_close_on_exec' "$REPO_ROOT/kernel/syscall.c"
      require_grep 'SYS_O_CLOEXEC' "$REPO_ROOT/include/syscall.h"
    else
      require_grep 'process:[[:space:]]*"claimable_with_ring3_fork_wait_exit_reap_exec_replacement_tests"' "harness_profile.yaml"
      require_grep 'test-deep:.*test-process-syscall.*test-process-lifecycle' "$REPO_ROOT/Makefile"
    fi
    require_grep 'process_fork' "$REPO_ROOT/kernel/process.c"
    require_grep 'scheduler_block_current' "$REPO_ROOT/kernel/scheduler.c"
    require_grep 'syscall_dispatch' "$REPO_ROOT/kernel/syscall.c"
    require_grep 'paging_clone_directory' "$REPO_ROOT/kernel/paging.c"
  elif grep -q 'ENABLE_PROCESS_SYSCALL_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-process-syscall' "$REPO_ROOT/Makefile" && grep -q 'PROCESS_OK' "$REPO_ROOT/scripts/process_syscall_test.sh"; then
    require_grep 'process:[[:space:]]*"claimable_with_user_process_record_ring3_entry_address_space_and_process_syscall_elf_entry_tests"' "harness_profile.yaml"
  elif grep -q 'ENABLE_ADDRESS_SPACE_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-address-space' "$REPO_ROOT/Makefile" && grep -q 'ADDRSPACE_ISOLATION_OK' "$REPO_ROOT/scripts/address_space_test.sh"; then
    require_grep 'process:[[:space:]]*"claimable_with_user_process_record_ring3_entry_and_address_space_isolation_tests"' "harness_profile.yaml"
  else
    require_grep 'process:[[:space:]]*"partial_claimable_user_process_record_ring3_entry_test"' "harness_profile.yaml"
  fi
  require_grep 'test-deep:.*test-usermode' "$REPO_ROOT/Makefile"
else
  require_grep 'user_mode:[[:space:]]*"not_claimable_no_ring3_transition_test"' "harness_profile.yaml"
fi
if grep -q 'test-shell-io' "$REPO_ROOT/Makefile" && grep -q 'SHELL_ECHO_OK' "$REPO_ROOT/scripts/shell_io_test.sh"; then
  require_grep 'shell_echo:[[:space:]]*"claimable_with_shell_io_test"' "harness_profile.yaml"
  require_grep 'test-deep:.*test-shell-io' "$REPO_ROOT/Makefile"
fi
if grep -q 'ENABLE_REDTEAM_SELFTEST' "$REPO_ROOT/kernel/kernel.c" && grep -q 'test-red-team' "$REPO_ROOT/Makefile" && grep -q 'test-blue-team' "$REPO_ROOT/Makefile" && grep -q 'RED_DEFENSES_OK' "$REPO_ROOT/scripts/red_team_test.sh"; then
  require_grep 'security_posture:' "harness_profile.yaml"
  require_grep 'known_red_team_attacks_blocked_security_not_complete' "harness_profile.yaml"
  require_grep 'red_blue_regression_blocking' "harness_profile.yaml"
  require_grep 'blocked_findings:' "harness_profile.yaml"
  require_grep 'make test-red-team' "harness_profile.yaml"
  require_grep 'make test-blue-team' "harness_profile.yaml"
  require_grep 'RT-HARNESS-001' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-HARNESS-003' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-EXEC-001' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-FS-001' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-FS-002' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-EXEC-002' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-ELF-001' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-EXEC-003' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-PROC-001' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-PROC-002' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-SYSCALL-001' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-SCHED-001' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-VM-001' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-VM-002' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-VM-003' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-VM-004' "red-team/ATTACK_CATALOG.md"
  require_grep 'RT-HARNESS-001' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-HARNESS-003' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-EXEC-001' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-FS-001' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-FS-002' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-EXEC-002' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-ELF-001' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-EXEC-003' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-PROC-001' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-PROC-002' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-SYSCALL-001' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-SCHED-001' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-VM-001' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-VM-002' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-VM-003' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-VM-004' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-HARNESS-001' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-HARNESS-003' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-EXEC-001' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-FS-001' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-FS-002' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-EXEC-002' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-ELF-001' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-EXEC-003' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-PROC-001' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-PROC-002' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-SYSCALL-001' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-SCHED-001' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-VM-001' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-VM-002' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-VM-003' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-VM-004' "blue-team/PATCH_PLAYBOOKS.md"
  require_grep 'RT-HARNESS-001' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-HARNESS-003' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-EXEC-001' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-FS-001' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-FS-002' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-EXEC-002' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-ELF-001' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-EXEC-003' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-PROC-001' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-PROC-002' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-SYSCALL-001' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-SCHED-001' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-VM-001' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-VM-002' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-VM-003' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RT-VM-004' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_MARKER_FORGERY_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_MARKER_REPLAY_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_SYSCALL_PRIVILEGE_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_EXEC_RESIDUAL_MAPPING_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_SCHED_YIELD_MIXING_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_SIMPLEFS_DOS_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_VFS_NAMESPACE_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_EXEC_FD_LEAK_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_ELF_OVERLAP_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_EXEC_FAILURE_CLEANUP_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_PROCESS_DESTROY_CLEANUP_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_FORK_FAILURE_CLEANUP_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_VM_COW_ALIAS_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_VM_REFCOUNT_UNDERFLOW_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_VM_GUARD_BYPASS_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_VM_FAULT_ROLLBACK_BLOCKED' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'blocked_by_blue_team' "$REPO_ROOT/scripts/red_team_test.sh"
  require_grep 'RED_MARKER_FORGERY_BLOCKED' "red-team/README.md"
  require_grep 'RED_SYSCALL_PRIVILEGE_BLOCKED' "red-team/README.md"
  require_grep 'RED_EXEC_RESIDUAL_MAPPING_BLOCKED' "red-team/README.md"
  require_grep 'RED_SCHED_YIELD_MIXING_BLOCKED' "red-team/README.md"
  require_grep 'RED_SIMPLEFS_DOS_BLOCKED' "red-team/README.md"
  require_grep 'RED_VFS_NAMESPACE_BLOCKED' "red-team/README.md"
  require_grep 'RED_EXEC_FD_LEAK_BLOCKED' "red-team/README.md"
  require_grep 'RED_ELF_OVERLAP_BLOCKED' "red-team/README.md"
  require_grep 'RED_EXEC_FAILURE_CLEANUP_BLOCKED' "red-team/README.md"
  require_grep 'RED_PROCESS_DESTROY_CLEANUP_BLOCKED' "red-team/README.md"
  require_grep 'RED_FORK_FAILURE_CLEANUP_BLOCKED' "red-team/README.md"
  require_grep 'RED_VM_COW_ALIAS_BLOCKED' "red-team/README.md"
  require_grep 'RED_VM_REFCOUNT_UNDERFLOW_BLOCKED' "red-team/README.md"
  require_grep 'RED_VM_GUARD_BYPASS_BLOCKED' "red-team/README.md"
  require_grep 'RED_VM_FAULT_ROLLBACK_BLOCKED' "red-team/README.md"
  require_grep 'RED_DEFENSES_OK' "red-team/README.md"
  require_grep 'blocked by current blue control' "blue-team/CURRENT_FINDINGS.md"
  require_grep 'RT-HARNESS-003' "harness_profile.yaml"
  require_grep 'RT-FS-002' "harness_profile.yaml"
  require_grep 'RT-EXEC-002' "harness_profile.yaml"
  require_grep 'RT-ELF-001' "harness_profile.yaml"
  require_grep 'RT-EXEC-003' "harness_profile.yaml"
  require_grep 'RT-PROC-001' "harness_profile.yaml"
  require_grep 'RT-PROC-002' "harness_profile.yaml"
  require_grep 'RT-SYSCALL-001' "harness_profile.yaml"
  require_grep 'RT-SCHED-001' "harness_profile.yaml"
  require_grep 'RT-VM-001' "harness_profile.yaml"
  require_grep 'RT-VM-002' "harness_profile.yaml"
  require_grep 'RT-VM-003' "harness_profile.yaml"
  require_grep 'RT-VM-004' "harness_profile.yaml"
  require_grep 'SYS_TEST_ABI' "$REPO_ROOT/kernel/syscall.c"
  require_grep 'SYSCALL_EPERM' "$REPO_ROOT/kernel/syscall.c"
  require_grep 'process_fd_close_on_exec' "$REPO_ROOT/kernel/syscall.c"
  require_grep 'SYS_O_CLOEXEC' "$REPO_ROOT/kernel/kernel.c"
  require_grep 'paging_destroy_address_space' "$REPO_ROOT/kernel/syscall.c"
  require_grep 'paging_destroy_address_space' "$REPO_ROOT/kernel/paging.c"
  require_grep 'paging_destroy_address_space' "$REPO_ROOT/kernel/process.c"
  require_grep 'path\[0\][[:space:]]*!=' "$REPO_ROOT/kernel/simplefs.c"
  require_grep 'ranges_overlap' "$REPO_ROOT/kernel/elf.c"
else
  fail "red/blue adversarial regression gate is incomplete"
fi

require_grep "qemu_runtime:" "harness_profile.yaml"
require_grep "mandatory:[[:space:]]*true" "harness_profile.yaml"
require_grep "override:[[:space:]]*\"QEMU_BIOS_DIR\"" "harness_profile.yaml"
require_grep "auto_discovery:[[:space:]]*false" "harness_profile.yaml"
require_grep "fallback:[[:space:]]*false" "harness_profile.yaml"
require_grep "skip_path:[[:space:]]*false" "harness_profile.yaml"
require_grep "QEMU emulator version 4[.]2[.]1" "$REPO_ROOT/scripts/qemu_runtime.sh"
require_grep "9ecd1852625a19430006fa1b2b94a7ae49e459e7044eae17db602572a987b95c" "$REPO_ROOT/scripts/qemu_runtime.sh"
require_grep "cdf057a71b07e3b52b19cbe210bdefa59250d01a9810b960f7fe1f98eed95a27" "$REPO_ROOT/scripts/qemu_runtime.sh"
require_grep "e7e2881a477678dd7daad694dc98e61109d87b74a91443d0cf082802a8991d6a" "$REPO_ROOT/scripts/qemu_runtime.sh"
require_grep "QEMU_BIOS_DIR must be explicitly set" "$REPO_ROOT/scripts/qemu_runtime.sh"
require_grep "qemu_runtime_record" "$REPO_ROOT/scripts/qemu_runtime.sh"
require_grep "qemu_runtime_validate" "$REPO_ROOT/scripts/qemu_runtime.sh"
require_grep "runtime_executed.*true" "$REPO_ROOT/scripts/qemu_runtime.sh"
require_grep "test-qemu-preflight:" "$REPO_ROOT/Makefile"
require_grep "QEMU_PREFLIGHT_UNSET_BLOCKED" "$REPO_ROOT/scripts/qemu_runtime_preflight_test.sh"
require_grep "QEMU_PREFLIGHT_HASH_BLOCKED" "$REPO_ROOT/scripts/qemu_runtime_preflight_test.sh"
require_grep "QEMU_PREFLIGHT_EARLY_EXIT_BLOCKED" "$REPO_ROOT/scripts/qemu_runtime_preflight_test.sh"
require_grep "QEMU_PREFLIGHT_EMPTY_SERIAL_BLOCKED" "$REPO_ROOT/scripts/qemu_runtime_preflight_test.sh"
require_grep "QEMU_PREFLIGHT_MISSING_MARKER_BLOCKED" "$REPO_ROOT/scripts/qemu_runtime_preflight_test.sh"

runtime_scripts="address_space_test.sh allocator_test.sh boot_test.sh e820_test.sh elf_loader_test.sh exception_test.sh exec_args_test.sh marker_surface_test.sh memory_test.sh paging_test.sh process_fd_test.sh process_lifecycle_test.sh process_syscall_test.sh ramdisk_test.sh red_team_test.sh scheduler_safety_test.sh scheduler_test.sh shell_io_test.sh shell_test.sh syscall_file_test.sh syscall_negative_test.sh syscall_test.sh timer_preemption_test.sh timer_test.sh usermode_test.sh vfs_test.sh vm_test.sh"
for script in $runtime_scripts; do
  require_grep "qemu_runtime[.]sh" "$REPO_ROOT/scripts/$script"
  require_grep "qemu_runtime_preflight" "$REPO_ROOT/scripts/$script"
  require_grep "qemu_runtime_begin" "$REPO_ROOT/scripts/$script"
  require_grep "qemu_runtime_verify" "$REPO_ROOT/scripts/$script"
done

if rg -n "SKIP_QEMU|opt/share/qemu|QEMU_BIOS_DIR:-/|timeout --preserve-status" "$REPO_ROOT/scripts" >/dev/null 2>&1; then
  fail "runtime scripts contain a QEMU bypass, fallback, or status-masking path"
else
  pass "runtime scripts require explicit fail-closed QEMU execution"
fi

require_grep "test-marker-surface:" "$REPO_ROOT/Makefile"
require_grep "test-deep:.*test-marker-surface.*test-exec-args" "$REPO_ROOT/Makefile"
require_grep "MARKER_SURFACE_ENOSYS_OK" "$REPO_ROOT/scripts/marker_surface_test.sh"
require_grep "ENABLE_MARKER_SURFACE_SELFTEST" "$REPO_ROOT/kernel/kernel.c"
require_grep "test_marker_permissions" "$REPO_ROOT/include/process.h"
require_grep "process_consume_test_marker" "$REPO_ROOT/kernel/syscall.c"
require_grep "SYSCALL_E2BIG" "$REPO_ROOT/include/syscall.h"
require_grep "EXEC_MAX_VECTOR_BYTES[[:space:]]*3072" "$REPO_ROOT/include/syscall.h"
require_grep "exec_copy_vector" "$REPO_ROOT/kernel/syscall.c"
require_grep "exec_build_user_stack" "$REPO_ROOT/kernel/syscall.c"
require_grep "EXEC_ARGS_LAYOUT_OK" "$REPO_ROOT/scripts/exec_args_test.sh"
require_grep "EXEC_ARGS_CONTENT_OK" "$REPO_ROOT/scripts/exec_args_test.sh"
if grep -q "SYSCALL_TEST_MARKER_TOKEN" "$REPO_ROOT/include/syscall.h"; then
  fail "retired public marker token remains in the syscall ABI"
else
  pass "public marker token is retired"
fi

if grep -Eq '^test-deep:.*test-red-team' "$REPO_ROOT/Makefile"; then
  fail "test-red-team must stay separate from functional test-deep"
else
  pass "test-red-team is separate from functional deep gates"
fi
if grep -Eq '^test-deep:.*test-blue-team' "$REPO_ROOT/Makefile"; then
  fail "test-blue-team must stay separate from functional test-deep"
else
  pass "test-blue-team is separate from functional deep gates"
fi
require_grep '^test-blue-team:[[:space:]]*test-red-team' "$REPO_ROOT/Makefile"
require_grep 'pending_deep_gates:[[:space:]]*\[\]' "harness_profile.yaml"
if grep -Eq 'scheduler-timer-preemption-proof|process-address-space-isolation-proof|memory-allocator-proof|paging-per-process-address-space-proof|syscall-user-mode-negative-path-proof|memory-map-and-frame-lifecycle-proof|scheduler-safety-proof|fork-wait-exec-replacement-hardening|per-process-fd-lifecycle' "harness_profile.yaml"; then
  fail "completed P0/P1/P2 proof tasks are still listed as next work"
else
  pass "completed core proof tasks are removed from next work"
fi
require_grep 'Do not add networking' "13-agent-routing-and-risk/README.md"
require_grep 'test-process-lifecycle' "11-reference/README.md"
require_grep 'test-process-fd' "11-reference/README.md"
require_grep 'waitpid-signals-pipes' "harness_profile.yaml"
require_grep 'test-vfs' "11-reference/README.md"
require_grep 'test-red-team' "11-reference/README.md"
require_grep 'test-vm' "11-reference/README.md"
require_grep 'test-vm' "13-agent-routing-and-risk/README.md"
require_grep 'Claim-aware routing matrix|Claim-aware MiMo routing|Routing Matrix' "13-agent-routing-and-risk/README.md"
require_grep 'Loop Traps Diagnosed' "13-agent-routing-and-risk/README.md"
require_grep 'Format Policy' "13-agent-routing-and-risk/README.md"
require_grep 'Default Gates vs Deep Gates' "06-validation/README.md"
require_grep 'Format Contract' "06-validation/README.md"
require_grep 'harness_profile[.]yaml' "AGENTS.md"
require_grep 'harness_profile[.]yaml' "06-validation/README.md"
require_grep 'package manager' "09-safety-and-security/README.md"
require_grep 'SHA-256' "09-safety-and-security/README.md"
require_grep 'curl[[:space:]]*\\|[[:space:]]*sh' "09-safety-and-security/README.md"

if grep -Eq 'scheduler:[[:space:]]*".*(timer|preempt)' "harness_profile.yaml"; then
  if grep -q 'timer_interrupt' "$REPO_ROOT/kernel/timer.c" && grep -q 'scheduler_preempt' "$REPO_ROOT/kernel/scheduler.c" && grep -q 'PREEMPT_OK' "$REPO_ROOT/scripts/timer_preemption_test.sh"; then
    pass "scheduler preemption claim is marker-backed"
  else
    fail "scheduler profile overclaims timer-driven preemption"
  fi
fi

if ! rg -q 'enter_user_mode|switch_to_usermode' "$REPO_ROOT/kernel" "$REPO_ROOT/include" 2>/dev/null; then
  require_grep 'user_mode:[[:space:]]*"not_claimable_no_ring3_transition_test"' "harness_profile.yaml"
fi

if rg -q 'int [$]0x80.*"b"' "$REPO_ROOT/kernel/kernel.c" 2>/dev/null && ! grep -q 'ENABLE_SYSCALL_ABI_SELFTEST' "$REPO_ROOT/kernel/kernel.c"; then
  require_grep 'syscall:[[:space:]]*"not_claimable_syscall_abi_unproven"' "harness_profile.yaml"
fi

require_grep 'make test-static-analysis' "harness_profile.yaml"
require_grep 'make test-red-team-tooling' "harness_profile.yaml"
require_grep 'make test-meta-loop' "harness_profile.yaml"
require_grep 'RT-TOOLING-001' "harness_profile.yaml"
require_grep 'RT-HARNESS-002' "harness_profile.yaml"
require_grep 'test-static-analysis:' "$REPO_ROOT/Makefile"
require_grep 'test-red-team-tooling:' "$REPO_ROOT/Makefile"
require_grep 'test-meta-loop:' "$REPO_ROOT/Makefile"
require_grep 'STATIC_SYNTAX_ALL_FEATURES_OK' "$REPO_ROOT/scripts/static_analysis_test.sh"
require_grep 'STATIC_HEADER_PROVENANCE_OK' "$REPO_ROOT/scripts/static_analysis_test.sh"
require_grep 'RED_TOOLING_HEADER_SHADOW_CONFIRMED' "$REPO_ROOT/scripts/tooling_red_team_test.sh"
require_grep 'RED_ADDRSPACE_ORACLE_HARDENED' "$REPO_ROOT/scripts/tooling_red_team_test.sh"
require_grep 'ffreestanding' "$REPO_ROOT/.vscode/c_cpp_properties.json"
require_grep 'RT-TOOLING-001' "red-team/ATTACK_CATALOG.md"
require_grep 'RT-HARNESS-002' "red-team/ATTACK_CATALOG.md"
require_grep 'RT-TOOLING-001' "blue-team/CURRENT_FINDINGS.md"
require_grep 'RT-HARNESS-002' "blue-team/PATCH_PLAYBOOKS.md"
require_grep 'Observe' "14-meta-loop/README.md"
require_grep 'Feed back' "14-meta-loop/README.md"

if command -v rg >/dev/null 2>&1; then
  rg -n 'nasm -f elf32[[:space:]]+boot/boot[.]asm' . --glob '!**/06-validation/**' --glob '!**/11-reference/**' && fail "boot sector ELF stale pattern found" || pass "no boot sector ELF stale pattern"
  rg -n 'dd if=build/boot[.]o' . --glob '!**/06-validation/**' --glob '!**/11-reference/**' && fail "boot.o dd stale pattern found" || pass "no boot.o dd stale pattern"
  rg -n 'OBJECTS[[:space:]]*=.*BOOT' . --glob '!**/06-validation/**' --glob '!**/11-reference/**' && fail "bootloader object in kernel objects pattern found" || pass "no bootloader object pattern"
  rg -n 'KERNEL_MAX_CHS_SECTORS|kernel_sector_limit:[[:space:]]*120|phase1_bios_geometry_chs' "$REPO_ROOT/Makefile" "harness_profile.yaml" && fail "stale phase-1 CHS loader profile found" || pass "no stale phase-1 CHS loader profile"
  rg -n 'an toàn 100[%]|isolated[[:space:]]+completely' . --glob '!**/06-validation/**' --glob '!**/11-reference/**' && fail "absolute safety claim found" || pass "no absolute safety claim"
  rg -n 's[e]cure[[:space:]]+OS|security[[:space:]]+compl[e]te|production-grade[[:space:]]+security|fully[[:space:]]+isolated' . --glob '!**/06-validation/**' --glob '!**/11-reference/**' && fail "broad security claim found" || pass "no broad security claim"
  rg -n 'stat -c%s|grep -q "\$marker"|> "\$SERIAL_LOG" 2>&1 \|\| true|-serial mon:stdio.*>.*build/serial[.]log' . --glob '!**/06-validation/**' --glob '!**/11-reference/**' && fail "weak parser/QEMU evidence pattern found" || pass "no weak parser/QEMU evidence pattern"
  rg -n 'echo "\[PASS\].*exception.*"|EXCEPTION PANIC TEST PASSED' "$REPO_ROOT/scripts/exception_test.sh" | rg -v 'panic_present|structured|===' && fail "exception test can pass without proving a fault" || pass "exception test requires structured panic evidence"
  rg -n 'int [$]0x0D' "$REPO_ROOT/kernel/kernel.c" && fail "GPF selftest uses software interrupt instead of protection violation" || pass "GPF selftest does not use software interrupt"
  rg -n 'echo_rendered|send_line[[:space:]]+e[[:space:]]+c[[:space:]]+h[[:space:]]+o|grep .*echo ok|grep .*\\^ok|echo "\[PASS\].*echo|echo command not listed in help|echo ok command returned ok' "$REPO_ROOT/scripts/shell_test.sh" && fail "shell test claims or probes echo through flaky default shell route" || pass "shell test does not overclaim echo"
  if grep -q 'SCHED_A' "$REPO_ROOT/scripts/scheduler_test.sh" && grep -q 'SCHED_B' "$REPO_ROOT/scripts/scheduler_test.sh" && grep -q 'SCHED_CONTEXT_OK' "$REPO_ROOT/scripts/scheduler_test.sh"; then
    pass "scheduler test requires task execution context markers"
  else
    fail "scheduler test lacks task execution context markers"
  fi
  if grep -q 'context switch verified' "$REPO_ROOT/scripts/scheduler_test.sh" && { ! grep -q 'SCHED_A' "$REPO_ROOT/scripts/scheduler_test.sh" || ! grep -q 'SCHED_B' "$REPO_ROOT/scripts/scheduler_test.sh" || ! grep -q 'SCHED_CONTEXT_OK' "$REPO_ROOT/scripts/scheduler_test.sh"; }; then
    fail "scheduler test overclaims context switch without task markers"
  else
    pass "scheduler context claim is marker-backed"
  fi
  rg -n 'no paging test markers|paging semantics verified' "$REPO_ROOT/scripts/paging_test.sh" && fail "paging test can pass without paging proof" || pass "paging test requires map/unmap evidence"
  rg -n 'CONFIG_PAGING_SELFTEST' "$REPO_ROOT/Makefile" "$REPO_ROOT/kernel" "$REPO_ROOT/include" "$REPO_ROOT/scripts" && fail "stale CONFIG_PAGING_SELFTEST flag name found in implementation" || pass "no stale CONFIG_PAGING_SELFTEST implementation flag"
  rg -n 'scheduler:[[:space:]]*"claimable_with_scheduler_test"|paging:[[:space:]]*"claimable_with_paging_test"|paging:[[:space:]]*"partial_claimable_map_unmap_permission_bookkeeping_test"|memory_info:[[:space:]]*"claimable_with_memory_detection_test"|syscall:[[:space:]]*"claimable_with_syscall_test"' "harness_profile.yaml" && fail "harness profile has stale broad or downgraded core claims" || pass "harness profile uses narrowed core claims"
else
  fail "rg not installed"
fi

if [ "$failures" -eq 0 ]; then
  echo "=== HARNESS CONTRACT PASSED ==="
  exit 0
fi

echo "=== HARNESS CONTRACT FAILED: $failures issue(s) ==="
exit 1
