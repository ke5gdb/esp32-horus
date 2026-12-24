idf_component_register(SRCS "horus_v3.c"
                            "rs41ng/horus_l2.c"
                            "rs41ng/horus_packet_v3.c"
                            "rs41ng/asn1/HorusBinaryV3.c"
                            "rs41ng/asn1/asn1crt.c"
                            "rs41ng/asn1/asn1crt_encoding.c"
                            "rs41ng/asn1/asn1crt_encoding_uper.c"
                            "rs41ng/asn1/assert_override.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "shim" "rs41ng" "rs41ng/asn1")
# The rs41ng directory is kept close to upstream, warnings included.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)
