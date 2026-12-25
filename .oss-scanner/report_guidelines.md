# How we would like reports written

## Layout and length

Under one page, in this order: Summary, Entry point, Root cause, Reproduction,
Impact, Suggested fix. One root cause per report.

## What every report should state

- The file and function at fault, and the commit it was found in.
- What the attacker controls: a ring-3 program, an ELF file, or a disk image.
- A complete reproducer: the `user/<name>.c` source or the script that makes the
  disk image, plus the exact commands.
- The COM1 output that shows the effect, such as the `KERNEL_PANIC` line.
- Whether the effect was observed in QEMU or only follows from reading the code.

## Style

Plain Markdown. Start the title with the component, for example `simplefs:`.
