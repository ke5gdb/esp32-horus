# Horus Binary v3 encoder

`rs41ng/` is copied from RS41ng (commit 264d972 of the local
`stm32_ll` branch, same tree as origin fda93a8) and is GPL-2.0. `shim/` stands in
for the RS41ng headers it expects. To update, copy the files again.

Local changes in `horus_packet_v3.c`, marked `esp32-horus`; reapply after an update:

- the "cal" field carries three values of our own instead of the DFM-17's four;
- the callsign and sequence number come from the caller, for one of each per band.
