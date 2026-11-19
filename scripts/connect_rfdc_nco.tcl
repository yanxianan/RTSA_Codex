# connect_rfdc_nco.tcl
#
# 把 RFDC 的 NCO 实时信号端口（NCO RTS）接到 PL 顶层，让中心频率可以由
# logic_top 直接驱动，不再依赖 IP 里写死的 1.7 GHz。
#
# 用法（在工程目录下）：
#   vivado -mode batch -source scripts/connect_rfdc_nco.tcl
#   vivado -mode batch -source scripts/connect_rfdc_nco.tcl -tclargs -dryrun
#
# -dryrun 只打印当前和使能后的引脚名，不改任何东西。

set dryrun 0
if {[lindex $argv 0] == "-dryrun"} {
    set dryrun 1
}

set proj_file [file normalize "DMA_2026_1012/DMA_2026_1012.xpr"]
if {![file exists $proj_file]} {
    puts "ERROR: 找不到工程 $proj_file"
    exit 1
}

open_project $proj_file
set bd_file [get_files -quiet AXI_DMA.bd]
if {$bd_file eq ""} {
    puts "ERROR: 工程里没有 AXI_DMA.bd"
    exit 1
}

# ---------------------------------------------------------------------------
# 0. 把新模块加进工程（已存在时 add_files 会自动忽略）
# ---------------------------------------------------------------------------
set rtl_dir [file normalize "DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new"]
set nco_rtl [file join $rtl_dir "nco_port_driver.v"]
if {[file exists $nco_rtl]} {
    if {[llength [get_files -quiet $nco_rtl]] == 0} {
        puts "INFO: 添加 $nco_rtl 到工程"
        add_files -norecurse $nco_rtl
        update_compile_order -fileset sources_1
    } else {
        puts "INFO: nco_port_driver.v 已在工程中"
    }
}

# ---------------------------------------------------------------------------
# 1. 使能 ADC NCO RTS
# ---------------------------------------------------------------------------
set rfdc [get_bd_cells -quiet usp_rf_data_converter_0]
if {$rfdc eq ""} {
    puts "ERROR: BD 里没有 usp_rf_data_converter_0"
    exit 1
}

puts "INFO: 当前 ADC_NCO_RTS = [get_property -quiet CONFIG.ADC_NCO_RTS $rfdc]"
if {!$dryrun} {
    set_property -dict [list CONFIG.ADC_NCO_RTS {true}] $rfdc
    puts "INFO: 已设置 ADC_NCO_RTS = true"
    # IP 端口列表变了，必须重新生成
    generate_target {instantiation_template synthesis implementation} $bd_file
    update_compile_order -fileset sources_1
}

# ---------------------------------------------------------------------------
# 2. 打印 NCO 相关引脚，便于确认命名
# ---------------------------------------------------------------------------
puts "---- NCO/RTS 相关引脚 ----"
set pins [get_bd_pins -quiet -of_objects $rfdc]
set nco_pins {}
foreach p $pins {
    set n [get_property NAME $p]
    if {[string match -nocase "*nco*" $n] || [string match -nocase "*rts*" $n]} {
        lappend nco_pins $p
        puts [format "  %-60s %s" $n [get_property DIR $p]]
    }
}
if {[llength $nco_pins] == 0} {
    puts "WARN: 没有找到 NCO 引脚。若刚使能 RTS，请先手工打开 IP 确认端口已生成。"
}

if {$dryrun} {
    puts "INFO: dryrun 结束，工程未修改"
    close_project
    exit 0
}

# ---------------------------------------------------------------------------
# 3. 按 tile 建立外部端口
# ---------------------------------------------------------------------------
# 期望的顶层名 -> 引脚匹配（tile 前缀 adc0/adc1，converter0）
set mapping {
    {adc0_nco_freq        {*adc0*converter0*nco_freq}}
    {adc0_nco_update      {*adc0*converter0*update_en}}
    {adc0_nco_phase_reset {*adc0*converter0*phase_reset}}
    {adc1_nco_freq        {*adc1*converter0*nco_freq}}
    {adc1_nco_update      {*adc1*converter0*update_en}}
    {adc1_nco_phase_reset {*adc1*converter0*phase_reset}}
}

proc find_pin {patterns} {
    foreach pat $patterns {
        foreach p [get_bd_pins -quiet] {
            if {[string match -nocase $pat [get_property NAME $p]]} {
                return $p
            }
        }
    }
    return ""
}

set missing {}
foreach entry $mapping {
    lassign $entry port_name patterns
    set pin [find_pin $patterns]
    if {$pin eq ""} {
        lappend missing $port_name
        continue
    }
    set existing [get_bd_ports -quiet $port_name]
    if {$existing ne ""} {
        delete_bd_objs $existing
    }
    make_bd_pins_external $pin
    set created [get_bd_ports -quiet -of_objects $pin]
    if {$created eq ""} {
        lappend missing $port_name
        continue
    }
    set_property name $port_name $created
    puts "INFO: $port_name <- [get_property NAME $pin]"
}

# clk_adc：RFDC 的 clk_adc0 输出，作为 NCO 端口的采样时钟
set clk_pin [find_pin {*rf_data_converter_0/clk_adc0 *rf_data_converter_0/clk_adc0_0}]
if {$clk_pin ne ""} {
    set existing [get_bd_ports -quiet adc_clk]
    if {$existing ne ""} { delete_bd_objs $existing }
    make_bd_pins_external $clk_pin
    set created [get_bd_ports -quiet -of_objects $clk_pin]
    if {$created ne ""} {
        set_property name adc_clk $created
        puts "INFO: adc_clk <- [get_property NAME $clk_pin]"
    }
} else {
    lappend missing adc_clk
}

if {[llength $missing] > 0} {
    puts "WARN: 以下端口没有连上，需要按实际引脚名手工补：$missing"
    puts "WARN: 工程未保存，避免留下半成品 BD"
    close_project
    exit 2
}

save_bd_design
regenerate_bd_layout
validate_bd_design
generate_target {instantiation_template synthesis implementation} $bd_file
update_compile_order -fileset sources_1
puts "INFO: BD 已更新并保存。请确认 DMA_TOP.v 的端口名与上面一致，然后重新综合。"
close_project
