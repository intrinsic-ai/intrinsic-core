; Copyright 2026 Intrinsic Innovation LLC
;
; Licensed under the Apache License, Version 2.0 (the "License");
; you may not use this file except in compliance with the License.
; You may obtain a copy of the License at
;
;     https://www.apache.org/licenses/LICENSE-2.0
;
; Unless required by applicable law or agreed to in writing, software
; distributed under the License is distributed on an "AS IS" BASIS,
; WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
; See the License for the specific language governing permissions and
; limitations under the License.

; State proto updates.
;
; Rules to update the RunMetadata state proto and the Operation proto on state
; updates.

; Requires:
; - behavior_tree.clp: general behavior tree access
; - saliences.clp: salience globals

; --------------------------------- FUNCTIONS ---------------------------------

(deffunction run-metadata-proto-update-field (?run-metadata-proto-path ?value ?operation-name)
  (if (debug-experiment-active EXP_LOOP_RESET_SKIP_STATE_PROTO_UPDATE) then
    (return)
  )
  (do-for-fact ((?op operation-envelope)) (eq ?op:name ?operation-name)
    (if (<> ?op:run-metadata-proto 0) then
      (pb-set-field ?op:run-metadata-proto
                    ?run-metadata-proto-path
                    ?value)
    )
  )
)

(deffunction run-metadata-proto-clear-field (?run-metadata-proto-path ?operation-name)
  (if (debug-experiment-active EXP_LOOP_RESET_SKIP_STATE_PROTO_UPDATE) then
    (return)
  )
  (do-for-fact ((?op operation-envelope)) (eq ?op:name ?operation-name)
    (if (<> ?op:run-metadata-proto 0) then
      (pb-clear-field ?op:run-metadata-proto
                      ?run-metadata-proto-path)
    )
  )
)

(deffunction run-metadata-proto-set-map-value
    (?run-metadata-proto-path ?key ?value ?operation-name)
  (if (debug-experiment-active EXP_LOOP_RESET_SKIP_STATE_PROTO_UPDATE) then
    (return)
  )
  (do-for-fact ((?op operation-envelope)) (eq ?op:name ?operation-name)
    (if (<> ?op:run-metadata-proto 0) then
      (pb-set-map-value ?op:run-metadata-proto
                        ?run-metadata-proto-path
                        ?key ?value)
    )
  )
)

; Updates execution_time in the RunMetadata proto.
;
; Called whenever the duration of the operation's time-measurement changes (see
; time_measurement.clp).
;
; Args:
;   ?duration: Execution duration in seconds. Values <= 0.0 mean the operation
;     has not started executing yet, was reset, or the duration could not be
;     calculated. In that case the field is cleared.
;   ?operation-name: Name of the operation
(deffunction run-metadata-proto-update-execution-time (?duration ?operation-name)
  (if (<= ?duration 0.0)
    then
      (run-metadata-proto-clear-field "execution_time" ?operation-name)
    else
      (bind ?duration-values (seconds-to-duration ?duration))
      (run-metadata-proto-update-field "execution_time.seconds"
                                       (nth$ 1 ?duration-values)
                                       ?operation-name)
      (run-metadata-proto-update-field "execution_time.nanos"
                                       (nth$ 2 ?duration-values)
                                       ?operation-name)
  )
)

; Sets log_context in the RunMetadata proto.
;
; Args:
;   ?operation-name: Name of the operation
(deffunction run-metadata-proto-update-log-context (?operation-name)
  (bind ?context-proto (executive-state-create-context-proto ?operation-name))
  (if (<> ?context-proto 0) then
    (run-metadata-proto-update-field "log_context" ?context-proto
                                     ?operation-name)
    (pb-remove ?context-proto)
  )
)

; Sets tracing_info in the RunMetadata proto from the operation-envelope's
; skill-trace-handling, trace-id and trace-url slots.
;
; trace_id and trace_url are only set if the flag
; tracing-add-tracing-info-to-state is TRUE.
;
; These slots only change when starting or resetting an operation, so this
; function is only called in these cases. Like in GetOperationMetadata,
; tracing_info is not set before the operation is started for the first time.
;
; Args:
;   ?operation-name: Name of the operation
(deffunction run-metadata-proto-update-tracing-info (?operation-name)
  (do-for-fact ((?op operation-envelope)) (eq ?op:name ?operation-name)
    (run-metadata-proto-update-field "tracing_info.skill_trace_handling"
      (operation-skill-trace-handling-to-proto-mode ?op:skill-trace-handling)
      ?operation-name)
    (if (get-flag-value tracing-add-tracing-info-to-state)
     then
      ; Setting an empty string clears the field (no field presence).
      (run-metadata-proto-update-field "tracing_info.trace_id" ?op:trace-id
                                       ?operation-name)
      (run-metadata-proto-update-field "tracing_info.trace_url" ?op:trace-url
                                       ?operation-name)
    )
  )
)

; Clears decorators field in state proto if no decorators set.
;
; Args:
;   ?node: node to check and clear
;   ?state-proto: associate tree's state proto
;   ?operation-name: Name of the operation
(deffunction run-metadata-proto-clear-unused-decorators (?node ?operation-name)
  (if (debug-experiment-active EXP_LOOP_RESET_SKIP_STATE_PROTO_UPDATE) then
    (return)
  )
  (bind ?run-metadata-proto-path (fact-slot-value ?node run-metadata-proto-path))
  (if (neq ?run-metadata-proto-path "") then
    (do-for-fact ((?op operation-envelope)) (eq ?op:name ?operation-name)
      (if (<> ?op:run-metadata-proto 0) then
        (bind ?s-decorators-path (proto-path-join ?run-metadata-proto-path "decorators"))
        (bind ?decorators-proto (pb-get-field ?op:run-metadata-proto ?s-decorators-path))
        (if (pb-is-default ?decorators-proto) then
          (run-metadata-proto-clear-field ?s-decorators-path ?operation-name)
        )
        (pb-remove ?decorators-proto)
      )
    )
  )
)

(deffunction run-metadata-proto-sync-task-resources
  (?s-path-call-behavior ?parameter-proto ?operation-name)
  (bind ?s-path-resources-current
    (proto-path-join ?s-path-call-behavior "resources_current"))
  (run-metadata-proto-clear-field ?s-path-resources-current ?operation-name)

  (foreach ?resource-key
    (pb-get-map-keys ?parameter-proto "resources")
    (bind ?resource-specification-proto
      (pb-get-map-value ?parameter-proto "resources" ?resource-key))
    (bind ?resource-specification-proto-type (pb-which-oneof
      ?resource-specification-proto "resource_specification_type"))
    (switch ?resource-specification-proto-type
      (case handle then
        (run-metadata-proto-set-map-value ?s-path-resources-current
          ?resource-key
          (pb-get-field ?resource-specification-proto "handle") ?operation-name)
      )
      (case reference then
        (printout error (str-cat "BehaviorTree is executing task node "
          "with unassigned reference: " ?resource-key) crlf)
      )
    )
    (pb-remove ?resource-specification-proto)
  )
)

(deffunction run-metadata-proto-sync-task-skill-data
  (?s-path-call-behavior ?parameter-proto ?operation-name)
  ; Check this first to prevent an error log when returning MISSING-FIELD.
  ; This is often expected and normal here.
  (if (pb-has-field ?parameter-proto "skill_execution_data") then
    (bind ?skill-execution-proto
      (pb-get-field ?parameter-proto "skill_execution_data"))
    (if (neq ?skill-execution-proto MISSING-FIELD) then
      (run-metadata-proto-update-field
        (proto-path-join ?s-path-call-behavior "skill_execution_data")
        ?skill-execution-proto ?operation-name)
      (pb-remove ?skill-execution-proto)
    )
  )
)

; Resets execution state fields in the RunMetadata proto when a task node is reset.
;
; Args:
;   ?run-metadata-proto-path: Proto path for this task node
;   ?task-type: Task type (CALL-BEHAVIOR or EXECUTE-CODE)
;   ?operation-name: Name of the operation
(deffunction run-metadata-proto-reset-task-node-execution-info
  (?run-metadata-proto-path ?task-type ?operation-name)
  (switch ?task-type
    (case CALL-BEHAVIOR then
      (bind ?s-path-call-behavior
        (proto-path-join ?run-metadata-proto-path "task.call_behavior"))
      (run-metadata-proto-clear-field
        (proto-path-join ?s-path-call-behavior "resources_current")
        ?operation-name)
      (run-metadata-proto-clear-field
        (proto-path-join ?s-path-call-behavior "skill_execution_data")
        ?operation-name)
    )
    (case EXECUTE-CODE then
      (run-metadata-proto-clear-field
        (proto-path-join ?run-metadata-proto-path "task.execute_code.stdout")
        ?operation-name)
    )
  )
)

; Updates task.state in the RunMetadata proto and emits a
; TaskNodeStateChangeEvent.
;
; Args:
;   ?run-metadata-proto-path: Proto path for this task node
;   ?task-state: TaskNode.State proto enum symbol
;   ?operation-name: Name of the operation
(deffunction run-metadata-proto-update-task-node-state
  (?run-metadata-proto-path ?task-state ?operation-name)
  (bind ?path (proto-path-join ?run-metadata-proto-path "task.state"))
  (run-metadata-proto-update-field ?path ?task-state ?operation-name)
  (operation-events-add-task-node-state-change-event
    ?operation-name ?task-state ?run-metadata-proto-path)
)

; Maps a plan-action state to a BehaviorTree.TaskNode.State proto value.
;
; Args:
;   ?state: plan-action state symbol
; Returns:
;   The TaskNode.State enum value name as symbol
(deffunction task-node-proto-state-from-plan-action-state (?state)
  (switch ?state
    (case FOOTPRINT-CHECKING then (return CHECKING_FOOTPRINT))
    (case CANCELLATION-REQUESTED then (return CANCELING))
    (case CANCELLATION-PENDING then (return CANCELING))
    (case EXECUTION-SUCCEEDED then (return RUNNING))
    (case EXECUTION-FAILED then (return RUNNING))
  )
  (return (sym-cat (str-replace-all ?state "-" "_")))
)

; Maps a behavior-call-instance state to a BehaviorTree.TaskNode.State proto
; value.
;
; Args:
;   ?state: behavior-call-instance state symbol
; Returns:
;   The TaskNode.State enum value name as symbol
(deffunction task-node-proto-state-from-behavior-call-instance-state (?state)
  (switch ?state
    (case CANCELLATION-REQUESTED then (return CANCELING))
    ; TODO(timdn): update with suspend refactor
    (case SUSPENDING then (return RUNNING))
    (case SUSPENDED then (return RUNNING))
  )
  (return ?state)
)

; Maps a code-execution-instance state to a BehaviorTree.TaskNode.State proto
; value.
;
; Args:
;   ?state: code-execution-instance state symbol
; Returns:
;   The TaskNode.State enum value name as symbol
(deffunction task-node-proto-state-from-code-execution-instance-state (?state)
  (switch ?state
    (case CANCELATION-REQUESTED then (return CANCELING))
    (case CANCELATION-PENDING then (return CANCELING))
  )
  (return ?state)
)

; Maps a behavior-tree-condition state to a BehaviorTree.Condition.State proto
; value.
;
; Args:
;   ?state: behavior-tree-condition state symbol
; Returns:
;   The Condition.State enum value name as symbol
(deffunction condition-proto-state-from-condition-state (?state)
  (if (eq ?state START) then (return EVALUATING))
  (return ?state)
)

; ----------------------------------- RULES -----------------------------------

(defrule behavior-tree-state-proto-update-tree
  (declare (salience ?*SALIENCE-HIGHER*))
  ?tree <- (behavior-tree (id ?tree-id) (operation-name ?op)
                          (state ?state) (run-metadata-proto-state ?proto-state&~?state)
                          (run-metadata-proto-path ?run-metadata-proto-path))
  (or
   (behavior-tree (id ?tree-id) (parent-behavior-tree-id nil) (run-metadata-proto-path ""|"behavior_tree"))
   (behavior-tree (id ?tree-id) (parent-behavior-tree-id ~nil) (run-metadata-proto-path ~""))
  )
 =>
  (bind ?path (proto-path-join ?run-metadata-proto-path "state"))
  (run-metadata-proto-update-field ?path ?state ?op)

  (modify ?tree (run-metadata-proto-state ?state))

  (operation-events-add-tree-state-change-event
    ?op ?state ?run-metadata-proto-path)
)

(defrule behavior-tree-state-proto-update-node
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?tree-id) (operation-name ?op))
  ?node <- (behavior-tree-node (tree-id ?tree-id) (id ?node-id) (state ?state)
                               (failure-reason ?failure-reason)
                               (run-metadata-proto-state ?proto-state&~?state)
                               (run-metadata-proto-recovered-state
                                 ?run-metadata-proto-recovered-state)
                               (run-metadata-proto-path ?run-metadata-proto-path&~""))
 =>
  (bind ?path (proto-path-join ?run-metadata-proto-path "state"))
  (bind ?s-state (sym-cat (str-replace-all ?state "-" "_")))
  (if (eq ?s-state CANCELING_CONDITION) then (bind ?s-state CANCELING))
  (run-metadata-proto-update-field ?path ?s-state ?op)

  (bind ?was-recovered FALSE)
  (if (neq ?run-metadata-proto-recovered-state NONE) then
    (bind ?s-path-recovered (proto-path-join ?run-metadata-proto-path "recovered"))
    (if (eq ?state ?run-metadata-proto-recovered-state)
      then
        ; Update from recovery
        (run-metadata-proto-update-field ?s-path-recovered TRUE ?op)
        (bind ?was-recovered TRUE)
      else
        ; State was recovered before, but now the node is executing to a
        ; different state. Thus clear the recovered flag as its now based on
        ; execution.
        (run-metadata-proto-update-field ?s-path-recovered FALSE ?op)
        (bind ?run-metadata-proto-recovered-state NONE)
    )
  )

  (bind ?s-fr-path (proto-path-join ?run-metadata-proto-path "failure_reason"))
  (bind ?s-fr-state nil)
  (if (neq ?failure-reason UNKNOWN)
    then
      (bind ?s-fr-state (sym-cat (str-cat "FAILED_" ?failure-reason)))
      (run-metadata-proto-update-field ?s-fr-path ?s-fr-state ?op)
    else
      (run-metadata-proto-clear-field ?s-fr-path ?op)
  )

  (modify ?node (run-metadata-proto-state ?state)
                (run-metadata-proto-recovered-state ?run-metadata-proto-recovered-state))

  (operation-events-add-node-state-change-event ?op ?s-state ?was-recovered
                                                ?s-fr-state
                                                ?run-metadata-proto-path)
)

(defrule behavior-tree-state-proto-update-condition
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?tree-id) (operation-name ?op))
  ?cond <- (behavior-tree-condition (tree-id ?tree-id) (state ?state)
                                    (satisfied ?satisfied)
                                    (run-metadata-proto-state ?proto-state&~?state)
                                    (run-metadata-proto-path ?run-metadata-proto-path&~""))
 =>
  (modify ?cond (run-metadata-proto-state ?state))

  ; START and EVALUATING both map to proto EVALUATING. Only update the run
  ; metadata and publish an event if the proto-visible state changes.
  (bind ?s-state (condition-proto-state-from-condition-state ?state))
  (bind ?previous-s-state
    (condition-proto-state-from-condition-state ?proto-state))
  (if (neq ?s-state ?previous-s-state) then
    (bind ?path (proto-path-join ?run-metadata-proto-path "state"))
    (run-metadata-proto-update-field ?path ?s-state ?op)
    (if (eq ?s-state FINISHED) then
      (bind ?s-satisfied-path
        (proto-path-join ?run-metadata-proto-path "satisfied"))
      (run-metadata-proto-update-field ?s-satisfied-path ?satisfied ?op)
    )

    (operation-events-add-condition-state-change-event ?op ?s-state ?satisfied
                                                       ?run-metadata-proto-path)
  )
)

(defrule behavior-tree-state-proto-update-task-node-action
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?tree-id) (operation-name ?op))
  (behavior-tree-node (id ?node-id) (tree-id ?tree-id) (type TASK)
                      (task-action-uid ?task-action-uid)
                      (run-metadata-proto-path ?run-metadata-proto-path&~""))
  ?action <- (plan-action (uid ?task-action-uid) (state ?state)
                          (run-metadata-proto-state ?proto-state&~?state))
 =>
  (modify ?action (run-metadata-proto-state ?state))
  ; Several plan-action states map to the same proto state. Only update the run
  ; metadata and publish an event if the proto-visible state changes.
  (bind ?task-state (task-node-proto-state-from-plan-action-state ?state))
  (bind ?previous-task-state
    (task-node-proto-state-from-plan-action-state ?proto-state))
  (if (neq ?task-state ?previous-task-state) then
    (run-metadata-proto-update-task-node-state
      ?run-metadata-proto-path ?task-state ?op)
  )
)

(defrule behavior-tree-state-proto-update-task-node-behavior-instance
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?tree-id) (operation-name ?op))
  (behavior-tree-node (id ?node-id) (tree-id ?tree-id) (type TASK)
                      (task-type CALL-BEHAVIOR)
                      (behavior-call-instance-uid ?bci-uid)
                      (run-metadata-proto-path ?run-metadata-proto-path&~""))
  ?bci <- (behavior-call-instance (uid ?bci-uid) (state ?state)
                                  (run-metadata-proto-state ?proto-state&~?state))
 =>
  (modify ?bci (run-metadata-proto-state ?state))
  ; Several behavior-call-instance states map to the same proto state. Only
  ; update the run metadata and publish an event if the proto-visible state
  ; changes.
  (bind ?task-state
    (task-node-proto-state-from-behavior-call-instance-state ?state))
  (bind ?previous-task-state
    (task-node-proto-state-from-behavior-call-instance-state ?proto-state))
  (if (neq ?task-state ?previous-task-state) then
    (run-metadata-proto-update-task-node-state
      ?run-metadata-proto-path ?task-state ?op)
  )
)

(defrule behavior-tree-state-proto-update-task-node-code-execution-instance
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?tree-id) (operation-name ?op))
  (behavior-tree-node (tree-id ?tree-id) (id ?node-id) (type TASK)
                      (task-type EXECUTE-CODE)
                      (run-metadata-proto-path ?run-metadata-proto-path&~""))
  ?cei <- (code-execution-instance (operation-name ?op) (tree-id ?tree-id)
                                   (node-id ?node-id)
                                   (state ?state)
                                   (run-metadata-proto-state ?proto-state&~?state))
 =>
  (modify ?cei (run-metadata-proto-state ?state))
  ; Several code-execution-instance states map to the same proto state. Only
  ; update the run metadata and publish an event if the proto-visible state
  ; changes.
  (bind ?task-state
    (task-node-proto-state-from-code-execution-instance-state ?state))
  (bind ?previous-task-state
    (task-node-proto-state-from-code-execution-instance-state ?proto-state))
  (if (neq ?task-state ?previous-task-state) then
    (run-metadata-proto-update-task-node-state
      ?run-metadata-proto-path ?task-state ?op)
  )
)

(defrule behavior-tree-state-proto-update-task-node-code-execution-response-stdout
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?tree-id) (operation-name ?op))
  (behavior-tree-node (tree-id ?tree-id) (id ?node-id) (type TASK)
                      (task-type EXECUTE-CODE)
                      (run-metadata-proto-path ?run-metadata-proto-path&~""))
  ?ces <- (code-execution-response-stdout
                              (operation-name ?op) (tree-id ?tree-id)
                              (node-id ?node-id)
                              (stdout ?stdout)
                              (sequence ?current-sequence))
  (not (exists (code-execution-response-stdout
                              (operation-name ?op) (tree-id ?tree-id)
                              (node-id ?node-id)
                              (sequence ?seq&:(< ?seq ?current-sequence)))))
 =>
  (bind ?path
    (proto-path-join ?run-metadata-proto-path "task.execute_code.stdout[*]"))
  (run-metadata-proto-update-field ?path ?stdout ?op)
  (operation-events-add-task-node-execute-code-stdout-event
    ?op ?stdout ?run-metadata-proto-path)
  (retract ?ces)
)


(defrule behavior-tree-state-proto-update-loop-num-times
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?tree-id) (operation-name ?op))
  ?node <- (behavior-tree-node (tree-id ?tree-id) (id ?node-id) (type LOOP)
                      (loop-num-times ?loop-num-times)
                      (run-metadata-proto-num-iterations
                        ?proto-num-times&~?loop-num-times)
                      (run-metadata-proto-path ?run-metadata-proto-path&~""))
 =>
  (bind ?path (proto-path-join ?run-metadata-proto-path "loop.num_times"))
  (run-metadata-proto-update-field ?path ?loop-num-times ?op)
  (modify ?node (run-metadata-proto-num-iterations ?loop-num-times))
  (operation-events-add-counter-change-event
    ?op ?loop-num-times ?run-metadata-proto-path)
)

(defrule behavior-tree-state-proto-update-retry-num-tries
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?tree-id) (operation-name ?op))
  ?node <- (behavior-tree-node (tree-id ?tree-id) (id ?node-id) (type RETRY)
                      (retry-num-tries ?retry-num-tries)
                      (run-metadata-proto-num-iterations
                        ?proto-num-times&~?retry-num-tries)
                      (run-metadata-proto-path ?run-metadata-proto-path&~""))
 =>
  (bind ?path (proto-path-join ?run-metadata-proto-path "retry.num_tries"))
  (run-metadata-proto-update-field ?path ?retry-num-tries ?op)
  (modify ?node (run-metadata-proto-num-iterations ?retry-num-tries))
  (operation-events-add-counter-change-event
    ?op ?retry-num-tries ?run-metadata-proto-path)
)

(defrule behavior-tree-state-proto-update-breakpoint
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?tree-id) (operation-name ?op))
  ?node <- (behavior-tree-node (tree-id ?tree-id)
                               (id ?node-id)
                               (breakpoint-type ?type)
                               (run-metadata-proto-breakpoint-type ?proto-type&~?type)
                               (run-metadata-proto-path ?run-metadata-proto-path&~""))
 =>
  (bind ?path (proto-path-join ?run-metadata-proto-path "decorators.breakpoint"))
  (if (eq ?type NONE)
    then
      (run-metadata-proto-clear-field ?path ?op)
      (run-metadata-proto-clear-unused-decorators ?node ?op)
    else
      (run-metadata-proto-update-field ?path ?type ?op)
  )
  (modify ?node (run-metadata-proto-breakpoint-type ?type))
  (operation-events-add-breakpoint-change-event
    ?op ?tree-id ?node-id ?type ?run-metadata-proto-path)
)

(defrule behavior-tree-state-proto-update-execution-settings
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?tree-id) (operation-name ?op))
  ?node <- (behavior-tree-node (id ?node-id) (tree-id ?tree-id)
                               (execution-mode ?mode)
                               (execution-mode-result-state ?result-state)
                               (run-metadata-proto-path ?run-metadata-proto-path&~""))
  (or (behavior-tree-node (id ?node-id) (tree-id ?tree-id)
                          (run-metadata-proto-execution-mode ~?mode))
      (behavior-tree-node (id ?node-id) (tree-id ?tree-id)
                          (run-metadata-proto-execution-mode-result-state ~?result-state)))
 =>
  (bind ?path (proto-path-join ?run-metadata-proto-path "decorators.execution_settings"))
  (if (eq ?mode NORMAL)
    then
      (run-metadata-proto-clear-field ?path ?op)
      (run-metadata-proto-clear-unused-decorators ?node ?op)
    else
      (run-metadata-proto-update-field (proto-path-join ?path "mode")
                                         ?mode ?op)
      (bind ?path-result (proto-path-join ?path "disabled_result_state"))
      (if (eq ?result-state AUTO)
        then (run-metadata-proto-clear-field ?path-result ?op)
        else (run-metadata-proto-update-field ?path-result
                                                ?result-state ?op)
      )
  )
  (modify ?node (run-metadata-proto-execution-mode ?mode)
                (run-metadata-proto-execution-mode-result-state ?result-state))
  (operation-events-add-node-execution-settings-change-event
    ?op ?mode ?result-state ?run-metadata-proto-path)
)

(defrule run-metadata-proto-update-scene-id
  (declare (salience ?*SALIENCE-HIGHER*))
  ?op <- (operation-envelope (name ?operation-name)
                      (scene-id ?scene-id)
                      (run-metadata-proto-scene-id ~?scene-id)
  )
 =>
  (run-metadata-proto-update-field "scene_id" ?scene-id ?operation-name)
  (modify ?op (run-metadata-proto-scene-id ?scene-id))
  (operation-events-add-run-metadata-change-event ?operation-name)
)

(defrule run-metadata-proto-update-execution-mode
  (declare (salience ?*SALIENCE-HIGHER*))
  ?op <- (operation-envelope (name ?operation-name)
                      (execution-mode ?execution-mode)
                      (run-metadata-proto-execution-mode ~?execution-mode)
  )
 =>
  (run-metadata-proto-update-field "execution_mode"
                                   (operation-execution-mode-to-proto-mode ?execution-mode)
                                   ?operation-name)
  (modify ?op (run-metadata-proto-execution-mode ?execution-mode))
  (operation-events-add-run-metadata-change-event ?operation-name)
)

(defrule run-metadata-proto-update-simulation-mode
  (declare (salience ?*SALIENCE-HIGHER*))
  ?op <- (operation-envelope (name ?operation-name)
                      (simulation-mode ?simulation-mode)
                      (run-metadata-proto-simulation-mode ~?simulation-mode)
  )
 =>
  (run-metadata-proto-update-field "simulation_mode"
                                   (operation-sim-mode-to-proto-mode ?simulation-mode)
                                   ?operation-name)
  (modify ?op (run-metadata-proto-simulation-mode ?simulation-mode))
  (operation-events-add-run-metadata-change-event ?operation-name)
)

(defrule run-metadata-proto-update-start-tree-and-node
  (declare (salience ?*SALIENCE-HIGHER*))
  (behavior-tree (id ?start-tree-id)
                 (start-node-id ?start-node-id)
                 (root ?root-node-id))
  (or
    ?op <- (operation-envelope (name ?operation-name)
                               (operation-tree-id ?op-tree-id)
                               (start-tree-id ?start-tree-id)
                               (run-metadata-proto-start-tree-id ~?start-tree-id))
    ?op <- (operation-envelope (name ?operation-name)
                               (operation-tree-id ?op-tree-id)
                               (start-tree-id ?start-tree-id)
                               (run-metadata-proto-start-node-id ~?start-node-id))
  )
 =>
  (if (and (eq ?start-tree-id ?op-tree-id)
           (eq ?start-node-id ?root-node-id))
   then
    (run-metadata-proto-clear-field "start_tree_id" ?operation-name)
    (run-metadata-proto-clear-field "start_node_id" ?operation-name)
   else
    (run-metadata-proto-update-field "start_tree_id" ?start-tree-id ?operation-name)
    (run-metadata-proto-update-field "start_node_id" ?start-node-id ?operation-name)
  )
  (modify ?op (run-metadata-proto-start-tree-id ?start-tree-id)
              (run-metadata-proto-start-node-id ?start-node-id))
  (operation-events-add-run-metadata-change-event ?operation-name)
)

(defrule run-metadata-proto-update-start-time
  (declare (salience ?*SALIENCE-HIGHER*))
  (time-measurement (operation-name ?operation-name)
                    (start-time $?start-time))
  ?op <- (operation-envelope (name ?operation-name)
                             (run-metadata-proto-start-time $?proto-start-time&:(neq ?proto-start-time ?start-time)))
 =>
  (if (eq ?start-time (create$ 0 0))
    then
      (run-metadata-proto-clear-field "start_time" ?operation-name)
    else
      (bind ?ts-proto (time-to-timestamp-proto ?start-time))
      (run-metadata-proto-update-field "start_time" ?ts-proto ?operation-name)
      (pb-remove ?ts-proto)
  )
  (modify ?op (run-metadata-proto-start-time ?start-time))
  (operation-events-add-run-metadata-change-event ?operation-name)
)

(defrule run-metadata-proto-clear-start-time
  (declare (salience ?*SALIENCE-HIGHER*))
  (not (time-measurement (operation-name ?operation-name)))
  ?op <- (operation-envelope (name ?operation-name)
                             (run-metadata-proto-start-time $?proto-start-time&:(neq ?proto-start-time (create$ 0 0))))
 =>
  (run-metadata-proto-clear-field "start_time" ?operation-name)
  (modify ?op (run-metadata-proto-start-time 0 0))
  (operation-events-add-run-metadata-change-event ?operation-name)
)

(defrule operation-state-proto-update
  (declare (salience ?*SALIENCE-HIGHER*))
  ?op <- (operation-envelope (name ?operation-name)
                      (state ?state)
                      (run-metadata-proto-state ?prev-state&~?state)
                      (return-value-proto ?return-value-proto)
                      (operation-proto ?operation-proto)
  )
 =>
  (run-metadata-proto-update-field "operation_state" ?state ?operation-name)
  ; TODO(b/591735105): Remove once deprecated behavior_tree_state is removed.
  (run-metadata-proto-update-field
    "behavior_tree_state"
    (if (eq ?state PREPARING) then RUNNING else ?state)
    ?operation-name)
  (modify ?op (run-metadata-proto-state ?state))
  (operation-events-add-operation-state-change-event ?operation-name ?state)

  (if (<> ?operation-proto 0) then
    (switch ?state
      (case SUCCEEDED then
        (if (<> ?return-value-proto 0)
         then
          (bind ?response-proto
            (pb-create "intrinsic_proto.executive.RunResponse"))
          (pb-pack-to-any-field ?response-proto "result" ?return-value-proto)
          (pb-pack-to-any-field ?operation-proto "response" ?response-proto)
          (pb-remove ?response-proto)
         else
          (bind ?empty-any (pb-create "google.protobuf.Any"))
          (pb-set-field ?operation-proto "response" ?empty-any)
          (pb-remove ?empty-any)
        )
        (pb-set-field ?operation-proto "done" TRUE)
      )
      (case FAILED then
        (operation-proto-set-error ?operation-proto ?operation-name)
        (pb-set-field ?operation-proto "done" TRUE)
      )
      (case CANCELED then
        (bind ?error-proto (pb-create "google.rpc.Status"))
        ; 1 is the CANCELLED status code.
        (pb-set-field ?error-proto "code" 1)
        (pb-set-field ?error-proto "message"
                      "User cancellation of behavior tree finished.")
        (pb-set-field ?operation-proto "error" ?error-proto)
        (pb-remove ?error-proto)

        (pb-set-field ?operation-proto "done" TRUE)
      )
      (default
        ; Non-terminal states: ACCEPTED, PREPARING, RUNNING, SUSPENDING,
        ; SUSPENDED, CANCELING.
        (pb-clear-field ?operation-proto "response")
        (pb-clear-field ?operation-proto "error")
        (pb-set-field ?operation-proto "done" FALSE)
      )
    )
    ; Publish the result when the operation becomes done and once when a done
    ; operation leaves its terminal state, e.g., on reset.
    (bind ?terminal-states (create$ SUCCEEDED FAILED CANCELED))
    (if (or (member$ ?state ?terminal-states)
            (member$ ?prev-state ?terminal-states))
     then
      (operation-events-add-operation-result-change-event ?operation-name
                                                          ?operation-proto)
    )
  )
)
