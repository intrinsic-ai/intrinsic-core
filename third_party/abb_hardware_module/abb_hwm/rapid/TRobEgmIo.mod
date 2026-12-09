MODULE TRobEgmIo
    !-------------------------------------------------------------------------------------------------------------------
    !
    ! Module: TRobEgmIo [Loaded by the Intrinsic ABB hardware module over RWS]
    !
    ! Description:
    !   Exchanges digital signal values with the hardware module through the EGM RAPID data channel, next to an EGM
    !   joint motion or position stream started by the patched TRobEGM module.
    !
    !   Frames from the hardware module (EGM RAPIDtoRobot.dnum -> egm_io_in):
    !     [seq, n_do, do_1 .. do_n, seq]
    !   The hardware module flips RAPIDtoRobot.digVal (-> EGM_IO_TRIG) once for every new frame.
    !   Reports to the hardware module (egm_io_out -> EGM RAPIDfromRobot.dnum):
    !     [ack_seq, n_di, di_1 .. di_m, n_do, actual do_1 .. do_n]
    !
    !   Output semantics: the first frame after program start is the baseline and changes nothing. Afterwards, only
    !   outputs whose commanded value changed since the previous frame are set (last command wins).
    !
    !   The signals are bound by name with AliasIO in egmIoInit. The hardware module writes the names and counts over
    !   RWS before it starts the program.
    !
    !   Prerequisite: the deviceless digital input EGM_IO_TRIG (Access level All) in the IO configuration.
    !
    !-------------------------------------------------------------------------------------------------------------------

    ! Checked by the hardware module, which reloads this module if it differs.
    CONST string EGM_IO_VERSION := "4";

    ! Written by the hardware module over RWS while the program is stopped.
    PERS string egm_io_di_names{37} := ["","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","",""];
    PERS string egm_io_do_names{37} := ["","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","","",""];
    PERS num egm_io_n_di := 0;
    PERS num egm_io_n_do := 0;

    ! EGM RAPID data channel, passed to EGMActJoint as \DataFromSensor and \DataToSensor.
    PERS dnum egm_io_in{40} := [0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0];
    PERS dnum egm_io_out{40} := [0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0];

    ! The configured signals, bound with AliasIO.
    LOCAL VAR signaldi io_di{37};
    LOCAL VAR signaldo io_do{37};

    ! Output values of the last applied frame, valid once egm_io_have_baseline is TRUE.
    LOCAL VAR num egm_io_commanded{37};
    LOCAL VAR bool egm_io_have_baseline := FALSE;

    !---------------------------------------------------------
    ! Primary procedures
    !---------------------------------------------------------
    ! Binds the configured signals and resets the frame state. Called once at program start.
    PROC egmIoInit()
        ! AliasIO does not accept a PERS as the signal name (41688), so copy it to a VAR first.
        VAR string name;

        ! The loops over signals are guarded: FOR i FROM 1 TO 0 runs its body (also with STEP 1), so a count of 0
        ! must not reach it.
        IF egm_io_n_di > 0 THEN
            FOR i FROM 1 TO egm_io_n_di DO
                name := egm_io_di_names{i};
                AliasIO name, io_di{i};
            ENDFOR
        ENDIF
        IF egm_io_n_do > 0 THEN
            FOR i FROM 1 TO egm_io_n_do DO
                name := egm_io_do_names{i};
                AliasIO name, io_do{i};
            ENDFOR
        ENDIF
        ! Frames from a previous run must not be applied: seq 0 is never sent.
        FOR i FROM 1 TO 40 DO
            egm_io_in{i} := 0;
            egm_io_out{i} := 0;
        ENDFOR
        egm_io_have_baseline := FALSE;
    ENDPROC

    ! Applies new frames and reports the signal values while EGM is running. Called right after EGM was started with
    ! the data channel. Returns when EGM leaves the running state; a stop request leaves it earlier through the
    ! StateMachine's CHANGE_STATE long jump.
    !
    ! There is no event-driven wait on several signals, so inputs are reported whenever a frame arrives (the hardware
    ! module sends one at least every input_refresh_ms) and at the latest every 0.1 s.
    PROC egmIoLoop(VAR egmident id)
        VAR num lvl;
        VAR bool timed_out;

        ! Initial sync: a frame that arrived before the wait started does not trigger it.
        egmIoApply;
        egmIoReport;
        lvl := DInput(EGM_IO_TRIG);
        WHILE EGMGetState(id) = EGM_STATE_RUNNING DO
            WaitDI EGM_IO_TRIG, 1 - lvl \MaxTime:=0.1 \TimeFlag:=timed_out;
            IF DInput(EGM_IO_TRIG) <> lvl THEN
                lvl := DInput(EGM_IO_TRIG);
                egmIoApply;
            ENDIF
            egmIoReport;
        ENDWHILE
    ENDPROC

    !---------------------------------------------------------
    ! Auxiliary procedures
    !---------------------------------------------------------
    ! Applies the latest frame and acknowledges it.
    LOCAL PROC egmIoApply()
        VAR dnum f{40};
        VAR num n;
        VAR num value;
        VAR num tries := 0;
        VAR bool complete := FALSE;

        n := egm_io_n_do;
        ! EGM may write egm_io_in while it is copied. A single-statement copy has been seen to be consistent, but this
        ! is not guaranteed: check that head and tail match.
        ! NOT has the lowest priority in RAPID (below AND), hence the parentheses.
        WHILE (NOT complete) AND tries < 3 DO
            f := egm_io_in;
            tries := tries + 1;
            complete := f{1} <> 0 AND f{2} = NumToDnum(n) AND f{3 + n} = f{1};
        ENDWHILE
        IF NOT complete RETURN;

        IF n > 0 THEN
            FOR i FROM 1 TO n DO
                value := 0;
                IF f{2 + i} > 0.5 value := 1;
                IF egm_io_have_baseline AND value <> egm_io_commanded{i} THEN
                    SetDO io_do{i}, value;
                ENDIF
                egm_io_commanded{i} := value;
            ENDFOR
        ENDIF
        egm_io_have_baseline := TRUE;
        egm_io_out{1} := f{1};
    ENDPROC

    ! Reports the input values and the actual output values.
    LOCAL PROC egmIoReport()
        VAR num m;
        VAR num n;

        m := egm_io_n_di;
        n := egm_io_n_do;
        egm_io_out{2} := NumToDnum(m);
        IF m > 0 THEN
            FOR i FROM 1 TO m DO
                egm_io_out{2 + i} := NumToDnum(DInput(io_di{i}));
            ENDFOR
        ENDIF
        egm_io_out{3 + m} := NumToDnum(n);
        IF n > 0 THEN
            FOR i FROM 1 TO n DO
                egm_io_out{3 + m + i} := NumToDnum(DOutput(io_do{i}));
            ENDFOR
        ENDIF
    ENDPROC
ENDMODULE
