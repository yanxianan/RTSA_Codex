set root "D:/Study/codex/RTSA"
open_project $root/DMA_2026_1012/DMA_2026_1012.xpr

set ip [get_ips xfft_0]
set_property -dict [list \
    CONFIG.transform_length {4096} \
    CONFIG.run_time_configurable_transform_length {true} \
] $ip

reset_target all $ip
generate_target all $ip
export_ip_user_files -of_objects $ip -no_script -sync -force -quiet
puts "XFFT_UPGRADED_4096_OK"
exit
