; As small-case.ll, but two values are held, and both are none (null) on the second way. One register cannot serve both, so
; the late copy also survives on the processors where small-case.ll comes out right.
target triple = "x86_64-none-linux-android26"
declare ptr @make(ptr)
declare void @open_lenient(ptr)
declare void @open_strict(ptr)
declare void @release(ptr, ptr)
declare i32 @use(ptr, ptr)
declare i32 @__gxx_personality_v0(...)

define i32 @read_song(ptr %file, i1 %lenient) personality ptr @__gxx_personality_v0 {
entry:
  br i1 %lenient, label %repairing, label %strict
repairing:
  %made = call ptr @make(ptr %file)
  %other = call ptr @make(ptr %made)
  invoke void @open_lenient(ptr %file) to label %well unwind label %cleanup
strict:
  invoke void @open_strict(ptr %file) to label %well unwind label %cleanup
well:
  %held = phi ptr [ null, %strict ], [ %made, %repairing ]
  %held2 = phi ptr [ null, %strict ], [ %other, %repairing ]
  %result = call i32 @use(ptr %held, ptr %held2)
  ret i32 %result
cleanup:
  %held.on.throw = phi ptr [ null, %strict ], [ %made, %repairing ]
  %held2.on.throw = phi ptr [ null, %strict ], [ %other, %repairing ]
  %exception = landingpad { ptr, i32 } cleanup
  call void @release(ptr %held.on.throw, ptr %held2.on.throw)
  resume { ptr, i32 } %exception
}
