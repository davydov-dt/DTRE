# Run comparison scripts

Two scripts that read the runs `openrts-train-check` records, to set
openRTS's own cab devices against an installed library's behaviour
(docs/brakes-dll-replacement.md, steps 1 and 2). They read only the
recorded runs: the variables, outputs, sounds and screens seen while the
library ran.

- `python golden_report.py run.tsv [--car N] [--floats 24,40] [--flags 4,8,32]`:
  a golden run (`openrts-train-check --dll ... --record`) phase by phase.
- `python golden_compare.py golden.tsv openrts.tsv [--car N] [--displays 2,3,21]`:
  a run with openRTS's cab brake devices (`--brakes openrts`) against a
  golden run of Brakes.dll, phase by phase: the УР, the brake asked (the
  independent brake or the ЭПТ), the pipe, the cylinder and the displays.
- `openrts-train-check ... --script tests/data/golden/ed9m_klub.script --klub shadow`
  (no Python): openRTS's КЛУБ-У beside Brakes.dll's in the same run, every
  step set against Brakes.dll's variables; prints the steps that differ.
