//! Gives memory back that a stream no longer needs.
//!
//! glibc keeps a heap for nearly every thread and hardly returns what is freed in one. Every stream that
//! is opened has threads of its own, so what the last one had loaded ahead stayed behind, film after
//! film. With few heaps the next stream uses it again.
#![allow(unsafe_code, reason = "glibc has no other way to be told")]

use std::ffi::c_int;

/// Enough for the threads that play one stream not to wait for each other.
const HEAPS: c_int = 2;
const M_ARENA_MAX: c_int = -8;

unsafe extern "C" {
    fn mallopt(param: c_int, value: c_int) -> c_int;
}

/// For the start of the app, before there are other threads.
pub fn share_heaps() {
    // SAFETY: `mallopt` takes two integers and only changes how later allocations are served. One it does
    // not know is refused, which leaves everything as it was.
    unsafe {
        mallopt(M_ARENA_MAX, HEAPS);
    }
}
