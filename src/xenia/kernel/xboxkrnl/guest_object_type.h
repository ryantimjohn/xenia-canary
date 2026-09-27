/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XBOXKRNL_GUEST_OBJECT_TYPE_H_
#define XENIA_KERNEL_XBOXKRNL_GUEST_OBJECT_TYPE_H_

#include <cstdint>

namespace xe {
namespace kernel {
namespace xboxkrnl {

// The Ob layer's rules for object types a title defines itself.
//
// A title can define an object type of its own, an X_OBJECT_TYPE in its image
// with allocate, free, close and delete procedures, and create objects of it
// with ObCreateObject, which puts an X_OBJECT_HEADER naming that type in front
// of each object. The console's kernel checks references against that header
// and runs the type's procedures. xenia keeps a host-side XObject for every
// object a title holds a handle to, with a type of xenia's own, so these rules
// are where the two meet. They take plain values, so that they can be tested
// without a kernel; the export shims read the values from guest memory.

// Whether the type pointer read from an object's guest header names a type the
// title defined. type_ptr is 0 when the object has no readable header, and
// allocate_proc is that type's allocate procedure. is_xenia_type says whether
// type_ptr is one of the types xenia itself puts in the kernel's guest
// globals, whose objects keep today's behaviour. Every type ObCreateObject
// creates objects of has an allocate procedure, because that is what makes
// the object; the private type xenia writes into a header it allocates itself
// (XObject::CreateNative) is zero-filled, so it has none.
bool IsTitleObjectType(uint32_t type_ptr, uint32_t allocate_proc,
                       bool is_xenia_type);

// How ObReferenceObjectByHandle answers a caller that names the object type it
// expects.
enum class ObjectTypeCheck {
  // xenia's own type for the object is the caller's.
  kHostTypeMatches,
  // The object's own guest header names the caller's type: the title created
  // the object with ObCreateObject and a type of its own.
  kGuestTypeMatches,
  // xenia knows the object's type and it is not the caller's.
  kMismatch,
  // Neither xenia nor the object's header knows the caller's type.
  kUnknown,
};

// requested_type is the caller's X_OBJECT_TYPE pointer and is never 0 here.
// host_type is the guest X_OBJECT_TYPE xenia has for the object's host type,
// or 0 when it has none. header_type is the type pointer in the object's own
// X_OBJECT_HEADER, or 0 when the object has no readable header.
ObjectTypeCheck CheckObjectType(uint32_t requested_type, uint32_t host_type,
                                uint32_t header_type);

// Whether closing a handle to an object of a title-defined type runs the
// type's close procedure. The console's kernel runs it on every close and
// hands it the handle count as it stood before the close, so 1 means "this was
// the last handle"; the procedure itself decides what a close that is not the
// last one does. handle_count is that count, and 0 or less means the handle
// no longer names the object, so there is nothing to close.
bool ShouldRunCloseProcedure(uint32_t close_proc, int32_t handle_count);

// Whether ObOpenObjectByPointer takes a handle reference on top of the handle
// it hands out. A wrapper that XObject::GetNativeObject creates already holds
// the one handle its constructor added, and for an object of a title-defined
// type that handle is the one the title is given, so its count reaches zero
// on the title's NtClose. Every other object keeps the extra reference it has
// always been given.
bool OpenByPointerRetainsHandle(bool wrapper_existed, bool title_object_type);

}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XBOXKRNL_GUEST_OBJECT_TYPE_H_
