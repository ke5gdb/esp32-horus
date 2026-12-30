# Horus Binary v3 encoder

`rs41ng/` is copied from RS41ng (commit 264d972 of the local
`stm32_ll` branch, same tree as origin fda93a8) and is GPL-2.0. `shim/` stands in
for the RS41ng headers it expects. To update, copy the files again.

Local changes in `horus_packet_v3.c`, marked `esp32-horus`; reapply after an update:

- the "cal" field carries three values of our own instead of the DFM-17's four;
- the callsign and sequence number come from the caller, for one of each per band.

The format itself comes from Project Horus; its definition is maintained in
[horusdemodlib](https://github.com/projecthorus/horusdemodlib/tree/master/horusbinaryv3).
`HorusBinaryV3.asn1` here is RS41ng's variant for asn1scc, which lacks ASN.1 extensions.
Origins of each file are in the main README.
