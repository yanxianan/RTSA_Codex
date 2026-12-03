# connect_rfdc_nco.tcl
#
# Wire the RFDC's NCO real-time-signal (NCO RTS) ports to the PL top level so
# logic_top can drive the mixer NCO instead of the value hard-coded in the IP.
#
# Usage (from the repository root):
#   vivado -mode batch -source scripts/connect_rfdc_nco.tcl
#   vivado -mode batch -source scripts/connect_rfdc_nco.tcl -tclargs -dryrun
#
# -dryrun only reports the pin names before and after enabling the option.

set dryrun 0
if {[llength $argv] > 0 && [lindex $argv 0] eq "-dryrun"} {
    set dryrun 1
}

set proj_file [file normalize "DMA_2026_1012/DMA_2026_1012.xpr"]
if {![file exists $proj_file]} {
    puts "ERROR: project not found: $proj_file"
    exit 1
}

open_project $proj_file

set bd_file [get_files -quiet AXI_DMA.bd]
if {$bd_file eq ""} {
    puts "ERROR: AXI_DMA.bd is not part of the project"
    exit 1
}
open_bd_design $bd_file

# ---------------------------------------------------------------------------
# 0. Add the new RTL module if the project does not know it yet
# ---------------------------------------------------------------------------
set nco_rtl [file normalize "DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/nco_port_driver.v"]
if {[file exists $nco_rtl]} {
    if {[llength [get_files -quiet $nco_rtl]] == 0} {
        puts "INFO: adding nco_port_driver.v to the project"
        add_files -norecurse $nco_rtl
        update_compile_order -fileset sources_1
    } else {
        puts "INFO: nco_port_driver.v already in the project"
    }
}

# ---------------------------------------------------------------------------
# 1. Enable ADC NCO RTS
# ---------------------------------------------------------------------------
set rfdc [get_bd_cells -quiet usp_rf_data_converter_0]
if {$rfdc eq ""} {
    puts "ERROR: usp_rf_data_converter_0 not found in the block design"
    puts "       cells: [get_bd_cells]"
    exit 1
}

puts "INFO: ADC_NCO_RTS currently = [get_property -quiet CONFIG.ADC_NCO_RTS $rfdc]"
if {!$dryrun} {
    set_property -dict [list CONFIG.ADC_NCO_RTS {true}] $rfdc
    puts "INFO: ADC_NCO_RTS set to true"
    generate_target {instantiation_template synthesis implementation} $bd_file
    update_compile_order -fileset sources_1
}

# ---------------------------------------------------------------------------
# 2. Report NCO/RTS pins
# ---------------------------------------------------------------------------
puts "---- NCO/RTS pins on $rfdc ----"
set all_pins [get_bd_pins -quiet -of_objects $rfdc]
foreach p $all_pins {
    set n [get_property NAME $p]
    if {[string match -nocase "*nco*" $n] || [string match -nocase "*rts*" $n]} {
        puts [format "  %-64s %s" $n [get_property DIR $p]]
    }
}

if {$dryrun} {
    puts "INFO: dry run finished, nothing was modified"
    close_bd_design [current_bd_design]
    close_project
    exit 0
}

# ---------------------------------------------------------------------------
# 3. Create explicit external ports.
#
# The NCO pins belong to the "adcX_nco" interface, so make_bd_pins_external
# tries to build an interface port instead of a plain one.  Create the ports
# and the nets by hand: it keeps the names DMA_TOP expects and the warnings
# about "connection overridden" are the intended effect.
# ---------------------------------------------------------------------------
proc make_port {pin_path port_name dir width} {
    if {[llength [get_bd_pins -quiet $pin_path]] == 0} {
        return 0
    }
    set old [get_bd_ports -quiet $port_name]
    if {$old ne ""} {
        delete_bd_objs $old
    }
    if {$width > 1} {
        create_bd_port -dir $dir -from [expr {$width - 1}] -to 0 $port_name
    } else {
        create_bd_port -dir $dir $port_name
    }
    connect_bd_net [get_bd_pins $pin_path] [get_bd_ports $port_name]
    puts "INFO: $port_name ($dir $width) <- $pin_path"
    return 1
}

set missing {}
set pairs {
    {adc0_nco_freq        /adc0_01_nco_freq        I 48}
    {adc0_nco_phase       /adc0_01_nco_phase       I 18}
    {adc0_nco_phase_reset /adc0_01_nco_phase_rst   I 1}
    {adc0_nco_update_en   /adc0_01_nco_update_en   I 1}
    {adc0_nco_update_req  /adc0_nco_update_req     I 1}
    {adc0_nco_update_busy /adc0_nco_update_busy    O 1}
    {adc1_nco_freq        /adc1_01_nco_freq        I 48}
    {adc1_nco_phase       /adc1_01_nco_phase       I 18}
    {adc1_nco_phase_reset /adc1_01_nco_phase_rst   I 1}
    {adc1_nco_update_en   /adc1_01_nco_update_en   I 1}
    {adc1_nco_update_req  /adc1_nco_update_req     I 1}
    {adc1_nco_update_busy /adc1_nco_update_busy    O 1}
    {adc_clk              /clk_adc0                O 1}
}

foreach pair $pairs {
    lassign $pair port_name suffix dir width
    set pin_path "$rfdc$suffix"
    if {![make_port $pin_path $port_name $dir $width]} {
        puts "WARN: missing pin $pin_path"
        lappend missing $port_name
    }
}

if {[llength $missing] > 0} {
    puts "WARN: missing ports: $missing"
    puts "WARN: block design NOT saved, fix the pin names and rerun"
    close_bd_design [current_bd_design]
    close_project
    exit 2
}

save_bd_design
regenerate_bd_layout
validate_bd_design
generate_target {instantiation_template synthesis implementation} $bd_file
update_compile_order -fileset sources_1
puts "INFO: block design updated and saved"
close_bd_design [current_bd_design]
close_project
