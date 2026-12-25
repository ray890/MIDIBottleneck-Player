; The smallest form of the clang 18 fault (see README.md): two calls that can throw, one per way in, with the same
; "went well" block and the same clean-up block, and in both blocks the same choice of value: the object that was made, or
; none. On the second way ("strict") the clean-up block must see none (null). clang 18 sets it only after the call.
target triple = "aarch64-none-linux-android26"
declare ptr @make(ptr)
declare void @open_lenient(ptr)
declare void @open_strict(ptr)
declare void @release(ptr)
declare i32 @use(ptr)
declare i32 @__gxx_personality_v0(...)

define i32 @read_song(ptr %file, i1 %lenient) personality ptr @__gxx_personality_v0 {
entry:
  br i1 %lenient, label %repairing, label %strict
repairing:
  %made = call ptr @make(ptr %file)
  invoke void @open_lenient(ptr %file) to label %well unwind label %cleanup
strict:
  invoke void @open_strict(ptr %file) to label %well unwind label %cleanup
well:
  %held = phi ptr [ null, %strict ], [ %made, %repairing ]
  %result = call i32 @use(ptr %held)
  ret i32 %result
cleanup:
  %held.on.throw = phi ptr [ null, %strict ], [ %made, %repairing ]
  %exception = landingpad { ptr, i32 } cleanup
  call void @release(ptr %held.on.throw)
  resume { ptr, i32 } %exception
}
