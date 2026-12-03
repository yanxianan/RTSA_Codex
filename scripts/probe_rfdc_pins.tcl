set proj_file [file normalize "DMA_2026_1012/DMA_2026_1012.xpr"]
open_project $proj_file
set bd_file [get_files -quiet AXI_DMA.bd]
open_bd_design $bd_file
set rfdc [get_bd_cells -quiet usp_rf_data_converter_0]

puts "==== NCO / CLOCK pins ===="
foreach p [get_bd_pins -quiet -of_objects $rfdc] {
    set n [get_property NAME $p]
    if {[string match -nocase "*nco*" $n] || [string match -nocase "*clk*" $n]} {
        set w ""
        catch { set w "[get_property LEFT $p]:[get_property RIGHT $p] ($get_property TYPE $p)" }
        puts [format "  %-40s %s  %s" $n [get_property DIR $p] $w]
    }
}

puts "==== top level ports of the BD ===="
foreach p [get_bd_intf_ports -quiet] { puts "  INTF [get_property NAME $p]" }
foreach p [get_bd_ports -quiet] { puts "  PORT [get_property NAME $p] [get_property DIR $p]" }

close_bd_design [current_bd_design]
close_project
