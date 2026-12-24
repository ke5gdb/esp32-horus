/* The capture engine owns 0x40820000-0x40840000 while it runs. */
ASSERT(_iram_end <= 0x40820000, "capture memory overlaps IRAM")
ASSERT(_data_end <= 0x40820000, "capture memory overlaps data")
ASSERT(_bss_end <= 0x40820000, "capture memory overlaps BSS")
