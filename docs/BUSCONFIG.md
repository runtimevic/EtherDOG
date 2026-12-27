# Bus configuration

A bus configuration file describes one or more EtherCAT masters. It is loaded with `--config <file>` at startup or with the `configure` command. The root is a JSON array; each entry with `"protocol": "ETHERCAT"` becomes one master. Other entries are ignored. At most 4 masters.

Every field below is optional unless marked **required**. The defaults are shown.

```json
[
  {
    "name": "bus_a",
    "protocol": "ETHERCAT",
    "config": {
      "master": { ... },
      "slaves": [ { ... } ],
      "diagnostics": { ... }
    }
  }
]
```

`name` (default `"master"`) identifies the master in `status`, `layout` and the logs.

## master

| Field | Default | Meaning |
|---|---|---|
| `interface` | `"eth0"` | Network interface. A Windows NPF device path on Windows. |
| `cycle_time_us` | `1000` | Bus cycle: how often frames go on the wire, and how often data is exchanged with the client. |
| `receive_timeout_us` | `2000` | Time to wait for the frame to return (minimum 200). |
| `watchdog_timeout_cycles` | `3` | Accepted for compatibility; not used. |
| `task_priority` | `90` | SCHED_FIFO priority of the bus thread (1-99). |
| `safe_close` | `true` | Accepted for compatibility; not used. Outputs are always zeroed on stop and exit. |
| `log_level` | `"info"` | Accepted for compatibility; the process level is set with `--log-level`. |
| `interpolation` | absent | `{"sample_period_us": N, "extra_cycles": M}`. Required with any `slaves[].interpolate` entry, and only then. `sample_period_us` is the client's update period (at least two bus cycles, at most 50 ms, half the output timeout); `extra_cycles` (0-10, default 1) lengthens every ramp so that a client that is not synchronised with the bus never stalls it (0 only for a client synchronised with the bus). See [Interpolated entries](#interpolated-entries). |
| `routes` | `[]` | Slave-to-slave copies: `[{"from": {"position": N, "pdo": "0x1A00"}, "to": {"position": M, "pdo": "0x1600"} \| [ ... ]}]`. Copies a whole TxPDO of one slave into whole RxPDOs of others every bus cycle. See [Routes](#routes). |

## slaves[]

| Field | Default | Meaning |
|---|---|---|
| `position` | **required** | 1-based position on the bus. |
| `name` | `""` | Display name. |
| `type` | `"coupler"` | Free-form. |
| `vendor_id` | **required** | Hex string, non-zero. Checked against the bus when `startup_checks.check_vendor_id` is set. |
| `product_code` | **required** | Hex string, non-zero. Checked when `startup_checks.check_product_code` is set. |
| `revision` | `"0x0"` | Hex string. Informational. |
| `rx_pdos`, `tx_pdos` | `[]` | Output (RxPDO) and input (TxPDO) PDOs, in the order the slave maps them. A PDO index may appear once per slave across both lists. |
| `mandatory_pdos` | `[]` | Hex PDO indices the device requires to be assigned. The configuration is refused when one is missing from `rx_pdos`/`tx_pdos`. |
| `modular` | absent | Slot rules and modules of an ETG.5001 modular coupler; see below. |
| `channels` | `[]` | Named I/O points. Each one references a PDO entry. |
| `sdo_configurations` | `[]` | SDO writes applied in PRE-OP. |
| `config` | see below | Per-slave settings. |
| `interpolate` | `[]` | `[{"index": "0x607A", "subindex": 0}]`: 32-bit RxPDO entries the master interpolates between the client's samples. Needs `master.interpolation`. |

A PDO:

```json
{ "index": "0x1A00", "name": "Channel 1", "fixed": true,
  "entries": [ { "index": "0x6000", "subindex": 1, "bit_length": 1, "name": "Input", "data_type": "BOOL" } ] }
```

- Hex values (`vendor_id`, `product_code`, `revision`, indices, idents) are `0x` or `#x` followed by 1 to 8 hex digits.
- In each entry, `bit_length` is required, a whole number from 1 to 255, and `subindex` (default
  0) a whole number from 0 to 255; anything else rejects the configuration (they used to be
  narrowed to 8 bits silently).
- `fixed` (default `false`): the mapping is fixed in the device. On a slave that is not a
  modular coupler, EtherDOG reads the mapping object in PRE-OP before mapping and aborts the
  start when the device maps different entries. A mapping it cannot read is logged and skipped,
  except in a direction with interpolated entries or routes: read twice, and then the bus does not
  start.
- The PDOs of each direction must be the slave's assignment, in its order. EtherDOG places every
  entry by walking the configured PDOs from the slave's first bit, so after mapping it aborts the
  start when their total size, padding included, differs from the bits SOEM mapped for the slave
  in that direction (`Ibits`/`Obits`). Only the total is compared: a different assignment of the
  same size is not detected, except on slaves with interpolated entries or routes, whose
  assignment is read in PRE-OP and compared, order included (see [Routes](#routes)). EtherDOG does not write the PDO assignment (`0x1C12`/`0x1C13`): a
  device whose assignment is not the configured one needs it in `sdo_configurations`. A direction
  with no PDOs publishes nothing and is not compared. A configuration that leaves out the last
  PDOs of a direction, which used to start, is now refused.
- The FMMUs of a slave must cover those bits in each direction with PDOs. A slave whose data needs
  more than its 4 FMMUs would be left partly unmapped by SOEM; EtherDOG aborts the start.

- An entry with index `0x0000` (or data type `PAD`) is padding. It takes up bits but is not published.
- Data types: `BOOL`, `INT8`/`SINT`, `UINT8`/`USINT`, `INT16`/`INT`, `UINT16`/`UINT`, `INT32`/`DINT`, `UINT32`/`UDINT`, `INT64`/`LINT`, `UINT64`/`ULINT`, `REAL`/`REAL32`/`FLOAT`, `LREAL`/`REAL64`/`DOUBLE`, `PAD`.

A channel:

```json
{ "index": 0, "name": "Input 1", "type": "digital_input", "bit_length": 1,
  "pdo_index": "0x1A00", "pdo_entry_index": "0x6000", "pdo_entry_subindex": 1 }
```

An SDO:

```json
{ "index": "0x8000", "subindex": 1, "value": 3, "data_type": "UINT16", "name": "Filter" }
```

Two optional additions:

- `value_bytes` carries a raw byte-string payload instead of a numeric `value`. A string
  that starts with `0x` (or `0X`) is always decoded as hex pairs and must have an even,
  non-zero number of hex digits; any other string is taken as its UTF-8 bytes (no trailing
  NUL). A text payload that itself begins with `0x` therefore has to be sent in hex form.
  When present, `value` and the numeric range check are not consulted. Needed for ETG.5001
  module `InitCmd` writes like `0x80n0:03 = "UR20-4DI-P"` that no numeric type can represent.

  `data_type` for a byte-string write must be `VISIBLE_STRING`, `OCTET_STRING` or `STRING`;
  any other `data_type` with `value_bytes`, and any of these three without it, is refused at
  load.
- `complete_access`: `true` sends the SDO with CoE Complete Access (one PDU updates every
  sub-index of the object). Required for `0xF030` on couplers that advertise
  CompleteAccess. Defaults to `false`.

```json
{ "index": "0x8010", "subindex": 3, "value_bytes": "UR20-4DI-P",
  "data_type": "VISIBLE_STRING", "name": "Module name init" }
```

### slaves[].modular

```json
{ "slot_index_increment": 16,
  "slots": [ { "min_instances": 0, "max_instances": 63, "module_classes": ["Di", "Do"], "module_idents": [] } ],
  "modules": [ { "slot": 1, "ident": "0x00091F84", "class": "Di" } ] }
```

| Field | Meaning |
|---|---|
| `slot_index_increment` | Object index step from one slot to the next (ESI `SlotIndexIncrement`), 0 to 4095. With 0, module states are not read. |
| `slots[]` | The coupler's `<Slot>` definitions, in order. `min_instances` to `max_instances` (at least 1) physical slots each. A slot accepts a module whose ident is in `module_idents` or whose class is in `module_classes`; with both empty it accepts any module. |
| `modules[]` | The configured modules, in rising slot order, one per slot. `slot` is 1-based, `ident` is the module ident (hex), `class` its module class (optional). |

Physical slots 1 to the last configured one fill the slot definitions in order: a definition
takes slots until it holds `max_instances`, or, once it holds `min_instances`, until the next
module is one it does not accept. An empty slot counts towards the current definition. The
configuration is refused when a module lands in a definition that does not accept it, when the
slots run past the last definition, or when a definition ends with fewer than `min_instances`.

The module list (`0xF030`), module `InitCmd`s and PDO assignment are ordinary
`sdo_configurations`; `modular` only describes the station so EtherDOG can check it and
read the modules' diagnostics.

### slaves[].config

| Field | Default |
|---|---|
| `startup_checks.check_vendor_id` / `check_product_code` | `true` / `true` |
| `addressing.ethercat_address` | `0` (auto) |
| `timeouts.sdo_timeout_ms` / `init_to_preop_timeout_ms` / `safeop_to_op_timeout_ms` | `1000` / `3000` / `10000` |
| `watchdog.sm_watchdog_enabled` / `sm_watchdog_ms` | `true` / `100` |
| `watchdog.pdi_watchdog_enabled` / `pdi_watchdog_ms` | `false` / `100` |
| `distributed_clocks.enabled`, `sync_unit_cycle_us`, `sync0_enabled`, `sync0_cycle_us`, `sync0_shift_us`, `sync1_enabled`, `sync1_cycle_us`, `sync1_shift_us` | `false` / `0` |
| `distributed_clocks.sync0_cycle_ns`, `sync0_shift_ns`, `sync1_cycle_ns` | absent. Optional nanosecond values for cycles that are not whole microseconds (Beckhoff AX8000, ESI OpMode `DcSync62500`: `sync0_cycle_ns` = 62500). When present they win over the `*_us` value. `sync1_cycle_ns` is the SYNC1 delay after SYNC0, as in SOEM, and `0` means together with SYNC0 (without it, `sync1_cycle_us` = 0 means the sync unit cycle). They must be integers: `sync0_cycle_ns` ≥ 1, `sync1_cycle_ns` ≥ 0 (both up to 2^32−1) and `sync0_shift_ns` an int32. Anything else rejects the configuration |
| `strict_sdo` | `true`: a failed SDO write aborts the start |

### Interpolated entries

For a drive in cyclic synchronous position mode (CiA 402 `0x607A`) commanded by a client that
updates the setpoint once per task period, slower than the bus and not synchronised with it.
Each bus cycle, after the client's frame is applied, the master moves each interpolated entry in a
straight line from its current output to the newest sample over `round(sample_period_us /
cycle_time_us) + extra_cycles` cycles, then holds it. It never extrapolates: the output always
stays between the previous output and the newest sample.

- The client writes the samples: a sample is a value different from the previous one in a valid
  client frame. The master writes the ramp over it; `layout` marks the entry `"interpolated": true`.
- The first sample passes through unramped, and so does the first after at least two zero cycles
  of which the first went out in an exchange with the expected working counter (the drive saw its
  controlword at 0). After a single zero cycle, or zeros that were not delivered, the next sample
  ramps from the last output: the conservative choice, the drive may still be enabled.
- A session reopened without zeroed outputs in between keeps ramping from the current output.
- A cycle with the session lock held keeps the ramp going, like a cycle without a new frame.
- Values are 32-bit two's complement integers and wrap: differences are taken modulo 2^32.

Rejected at load: an entry that is not a 32-bit integer entry of one of the slave's RxPDOs
(`REAL32` and padding are refused), listed twice, or the destination of a route; `interpolation`
without entries or entries without it; a period of less than two cycles or above 50 ms. Rejected at start (the master goes to ERROR): an entry
not byte aligned in the process image, or a slave whose RxPDO assignment read from the device
(`0x1C12`) is not the configured one in the configured order (the layout only checks the total
size, and the entry's offset depends on the order), or cannot be read in two attempts, or belongs to a
modular slave or one without CoE.

### Routes

Each route copies a whole TxPDO of one slave (inputs) into a whole RxPDO of each destination
(outputs), every bus cycle, after the client's frame and the interpolated entries, without a round
trip through the client: FSoE frames between a safety logic and its terminals, or a power supply's
status word to the axes it feeds.

- The copy takes the input region of the previous exchange as it is, every cycle, whatever the
  working counter: a frame that did not come back leaves the old bytes, and copying them repeats
  the last data. A receiver that must not act on stale data has to detect it itself: FSoE by its
  sequence number, CRC and watchdog; a Beckhoff AX8620's PSM control word by its counter
  (`0x6000:0C`, the axis faults with 5182 when it stops). A route of plain data carries no such
  protection.
- All routes are copied in one pass from one snapshot of the inputs, so a copy never mixes two
  exchanges.
- Routes keep copying without a client session and while the client's outputs are zeroed: they do
  not belong to the client.
- Whatever the client writes into a route's destination is overwritten and ignored; `layout` marks
  it `"written_by_master": true`.

Rejected at load: an unknown slave, a `from` that is not one of its TxPDOs or a `to` that is not
one of its RxPDOs, PDOs of different sizes or not a whole number of bytes, a destination written
twice or holding an interpolated entry. Rejected at start: a PDO not byte aligned in the process
image, or a slave whose assignment read from the device (`0x1C13` of a source, `0x1C12` of a
destination) is not the configured one in the configured order or cannot be verified, as above: six FSoE connections of the same
size assigned in another order would otherwise be crossed without notice.

## diagnostics

`log_connections` (`true`), `log_data_access` (`false`), `log_errors` (`true`), `max_log_entries` (`10000`) and `status_update_interval_ms` (`500`) are accepted for compatibility.

## Limits

Per-master and per-slave buffers are heap-allocated at config load, so the only remaining
limits are the ones the protocols or EtherDOG's own addressing model enforce. A configuration
that cannot be allocated, or that fails a check above, is refused as a whole; nothing is
truncated.

| Item | Limit | Reason |
|---|---|---|
| Masters | 4 | Top-level cap; one bus per NIC in practice. |
| Slaves per master | hardware memory | Allocated per project at upload. |
| PDOs per slave, per direction | hardware memory | Allocated per project at upload. |
| Entries per PDO | hardware memory | Allocated per project at upload. |
| Channels per slave | hardware memory | Allocated per project at upload. |
| SDO configurations per slave | hardware memory | Allocated per project at upload. |
| Process image per direction | 65483 bytes | One data-channel datagram: the IPv4 UDP payload limit (65507) minus the 24-byte frame header. |

The IOmap is allocated at start from the configured PDOs. After the startup SDOs, and before
SOEM maps the process data, it grows to what the slaves report through the same sources SOEM
reads (CoE PDO assignment, SoE, SII), plus a per-slave alignment slack
(`ECAT_IOMAP_SLACK_PER_SLAVE`) and a floor (`ECAT_IOMAP_MIN_BYTES`). Allocation failures
surface as out-of-memory errors. The data-channel frame buffers are allocated from the layout
at start and freed at stop.

Names (masters, slaves, PDOs, entries) longer than 63 characters are shortened to 63.

## Protocol capabilities

The `hello` control-socket response advertises the EtherCAT feature set so a newer
editor can refuse to compile a project that targets this EtherDOG with features it does
not support. Current features:

| Name | Meaning |
|---|---|
| `ethercat.dynamic_alloc` | Buffers sized from the configuration; `modular`, `mandatory_pdos` and `fixed` are checked. |
| `ethercat.sdo_byte_string` | `sdo_configurations[].value_bytes` is honoured. |
| `ethercat.sdo_complete_access` | `sdo_configurations[].complete_access` is honoured. |
| `ethercat.scan_modules` | The `scan-modules` command reads `0xF050` on a slave ([PROTOCOL.md](PROTOCOL.md)). |
| `ethercat.diagnostics_slave` | The `diagnostics-slave` command reads a modular coupler's status ([PROTOCOL.md](PROTOCOL.md)). |
| `ethercat.interpolate` | `master.interpolation` and `slaves[].interpolate` are honoured ([Interpolated entries](#interpolated-entries)). |
| `ethercat.routes` | `master.routes` is honoured ([Routes](#routes)). |
| `ethercat.sdo_read` | The `sdo-read` command reads one SDO of a slave while the bus runs ([PROTOCOL.md](PROTOCOL.md)). |

## Example

[examples/ek1818_busconfig.json](../examples/ek1818_busconfig.json) is a Beckhoff EK1818: 8 digital inputs and 4 digital outputs.
