# Loaded by OpenOCD after init. The addresses match the mailbox in probe.c.
proc amr_command {command selector length {selector_length 2}} {
    write_memory 0x20000060 32 [list 0x2c $length 0xffffffff $selector $selector_length]
    mww 0x2000005c $command
    for {set i 0} {$i < 100} {incr i} {
        set state [read_memory 0x2000005c 32 6]
        if {[lindex $state 0] == 0} {
            if {$command != 4 && [lindex $state 3] != 0} {
                error [list COMMAND_FAILED $command $state]
            }
            return
        }
        sleep 10
    }
    error [list COMMAND_TIMEOUT $command]
}

proc amr_bus {hardware} {
    mww 0x2000005c 0
    sleep 40
    amr_command 10 $hardware 0
    echo [list I2C_HARDWARE [read_memory 0x2000108c 32 1]]
}

proc amr_feature {id length} {
    if {[catch {amr_command 5 $id $length} result]} { echo $result }
    echo [list HID_FEATURE $id [read_memory 0x20000068 32 1] [read_memory 0x20000074 8 $length]]
}

proc amr_native {} {
    amr_command 1 0x02 29 1
    set bytes [read_memory 0x20000074 8 29]
    set contacts [expr {[lindex $bytes 0] & 15}]
    echo [list CST128_NATIVE_STATUS_COUNT_BYTES [lindex $bytes 0] $contacts $bytes]
}

proc amr_start {mode capture_method} {
    if {$mode ni {0 3} || $capture_method ni {0 3 7}} {
        error "Use HID mode 0 or 3 and capture method 0, 3 or 7"
    }
    mww 0x2000005c 0
    sleep 40
    for {set i 0} {$i < 100} {incr i} {
        lassign [read_memory 0x20000000 32 2] magic done
        if {$magic == 0x414d5231 && $done == 1} { break }
        sleep 20
    }
    if {$i == 100} { error "Probe firmware did not finish starting" }
    amr_command 1 0x20 30
    set descriptor [read_memory 0x20000074 8 30]
    echo [list HID_DESCRIPTOR $descriptor]
    # Check the layout that the STM32 command encoder and input parser use.
    foreach {offset expected} {0 0x001e 2 0x0100 8 0x0024 10 27
                               16 0x0022 18 0x0023 20 0x0911 22 0x5288} {
        set value [expr {[lindex $descriptor $offset] | ([lindex $descriptor [expr {$offset + 1}]] << 8)}]
        if {$value != $expected} { error [list UNEXPECTED_HID_DESCRIPTOR_WORD $offset $value $expected] }
    }
    set report_length [expr {[lindex $descriptor 4] | ([lindex $descriptor 5] << 8)}]
    set report_register [expr {[lindex $descriptor 6] | ([lindex $descriptor 7] << 8)}]
    if {$report_length < 12 || $report_length > 512} { error [list INVALID_REPORT_LENGTH $report_length] }
    amr_command 2 0 0
    sleep 60
    amr_command 2 1 0
    sleep 100
    amr_command 2 0 0
    sleep 60
    amr_command 1 $report_register $report_length
    echo [list REPORT_DESCRIPTOR_START [read_memory 0x20000074 8 12]]
    amr_command 6 $mode 0
    amr_command 8 0 0
    amr_command 4 0 0
    mww 0x2000005c $capture_method
}

proc amr_snapshot {{timed 0}} {
    set control [lindex [read_memory 0x2000005c 32 1] 0]
    mww 0x2000005c 0
    sleep 40
    set capture [read_memory 0x20000274 32 2]
    echo [list IRQ_EDGES_LEVEL_SAMPLES [read_memory 0x20000050 32 3]]
    echo [list CAPTURE_COUNT_ERRORS $capture]
    echo [list ATTEMPTS_A5_PADDING_FALLING_LATCHES_FIXED_LENGTHS [read_memory 0x2000107c 32 4]]
    echo [list LAST_READ [read_memory 0x20000074 8 27]]
    set count [lindex $capture 0]
    set first [expr {$count > 128 ? $count - 128 : 0}]
    for {set index $first} {$index < $count} {incr index} {
        set slot [expr {0x2000027c + 28 * ($index % 128)}]
        echo [list SLOT $index [read_memory $slot 8 28]]
    }
    # The optional timestamp array requires firmware that includes it.
    if {$timed && $count > 0} {
        set size [expr {$count > 128 ? 128 : $count}]
        echo [list CAPTURE_TICKS_8MHZ [read_memory 0x20001090 32 $size]]
    }
    if {$control == 3 || $control == 7} { mww 0x2000005c $control }
}
