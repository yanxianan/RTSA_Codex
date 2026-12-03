open_project D:/Study/codex/RTSA/DMA_2026_1012/DMA_2026_1012.xpr
set f "D:/Study/codex/RTSA/DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/rom_blackman_harris_4096.v"
if {[llength [get_files -quiet *rom_blackman_harris_4096.v]] == 0} {
    add_files -norecurse -fileset sources_1 $f
}
update_compile_order -fileset sources_1
puts "XPR_UPDATED_OK"
exit
