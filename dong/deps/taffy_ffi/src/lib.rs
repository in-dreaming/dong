#![cfg_attr(not(test), no_std)]

extern crate alloc;

use alloc::boxed::Box;
use alloc::collections::BTreeSet;
use alloc::string::String;
use alloc::vec::Vec;
use core::ffi::{c_int, c_void};
use core::mem::{align_of, size_of};
use core::ptr;
use core::slice;

use taffy::geometry::Point;
use taffy::prelude::*;
use taffy::style::{
    AlignContent, AlignItems, AlignSelf, AvailableSpace, BoxSizing, Dimension, Display,
    FlexDirection, FlexWrap, GridAutoFlow, GridPlacement, GridTemplateComponent,
    GridTemplateRepetition, LengthPercentage, LengthPercentageAuto, MaxTrackSizingFunction,
    MinTrackSizingFunction, Overflow, Position, RepetitionCount, TrackSizingFunction,
};
use taffy::{Layout, NodeId, Style, TaffyError, TaffyTree};

// -----------------------------------------------------------------------------
// Minimal libc-backed allocator & abort panic handler (no_std staticlib)
// -----------------------------------------------------------------------------

#[cfg(not(test))]
mod sys_alloc {
    use core::alloc::{GlobalAlloc, Layout};
    use core::ffi::c_void;
    use core::mem::size_of;
    use core::ptr;

    unsafe extern "C" {
        fn malloc(size: usize) -> *mut c_void;
        fn calloc(nmemb: usize, size: usize) -> *mut c_void;
        fn realloc(ptr: *mut c_void, size: usize) -> *mut c_void;
        fn free(ptr: *mut c_void);
        pub(super) fn abort() -> !;
    }

    const MAX_NATIVE_ALIGN: usize = if 2 * size_of::<usize>() < 16 {
        2 * size_of::<usize>()
    } else {
        16
    };

    struct LibcAlloc;

    #[global_allocator]
    static ALLOC: LibcAlloc = LibcAlloc;

    #[inline]
    unsafe fn alloc_overaligned(size: usize, align: usize) -> *mut u8 {
        let header = size_of::<*mut u8>();
        let Some(total) = size.checked_add(align).and_then(|v| v.checked_add(header)) else {
            return ptr::null_mut();
        };
        let raw = unsafe { malloc(total) as *mut u8 };
        if raw.is_null() {
            return ptr::null_mut();
        }
        let start = (raw as usize) + header;
        let aligned = (start + (align - 1)) & !(align - 1);
        let user = aligned as *mut u8;
        unsafe {
            ptr::write((user as *mut *mut u8).sub(1), raw);
        }
        user
    }

    unsafe impl GlobalAlloc for LibcAlloc {
        unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
            if layout.size() == 0 {
                return layout.align() as *mut u8;
            }
            if layout.align() <= MAX_NATIVE_ALIGN {
                unsafe { malloc(layout.size()) as *mut u8 }
            } else {
                unsafe { alloc_overaligned(layout.size(), layout.align()) }
            }
        }

        unsafe fn alloc_zeroed(&self, layout: Layout) -> *mut u8 {
            if layout.size() == 0 {
                return layout.align() as *mut u8;
            }
            if layout.align() <= MAX_NATIVE_ALIGN {
                unsafe { calloc(1, layout.size()) as *mut u8 }
            } else {
                let ptr = unsafe { alloc_overaligned(layout.size(), layout.align()) };
                if !ptr.is_null() {
                    unsafe { ptr::write_bytes(ptr, 0, layout.size()) };
                }
                ptr
            }
        }

        unsafe fn dealloc(&self, ptr: *mut u8, layout: Layout) {
            if layout.size() == 0 || ptr.is_null() {
                return;
            }
            if layout.align() <= MAX_NATIVE_ALIGN {
                unsafe { free(ptr as *mut c_void) };
            } else {
                let raw = unsafe { ptr::read((ptr as *mut *mut u8).sub(1)) };
                unsafe { free(raw as *mut c_void) };
            }
        }

        unsafe fn realloc(&self, ptr: *mut u8, layout: Layout, new_size: usize) -> *mut u8 {
            if new_size == 0 {
                unsafe { self.dealloc(ptr, layout) };
                return layout.align() as *mut u8;
            }
            if layout.size() == 0 || ptr.is_null() {
                return match Layout::from_size_align(new_size, layout.align()) {
                    Ok(new_layout) => unsafe { self.alloc(new_layout) },
                    Err(_) => ptr::null_mut(),
                };
            }
            if layout.align() <= MAX_NATIVE_ALIGN {
                unsafe { realloc(ptr as *mut c_void, new_size) as *mut u8 }
            } else {
                let new_ptr = unsafe { alloc_overaligned(new_size, layout.align()) };
                if !new_ptr.is_null() {
                    let copy_len = layout.size().min(new_size);
                    unsafe {
                        ptr::copy_nonoverlapping(ptr, new_ptr, copy_len);
                        let raw = ptr::read((ptr as *mut *mut u8).sub(1));
                        free(raw as *mut c_void);
                    }
                }
                new_ptr
            }
        }
    }

    #[panic_handler]
    fn panic(_info: &core::panic::PanicInfo<'_>) -> ! {
        unsafe { abort() }
    }
}

// -----------------------------------------------------------------------------
// C ABI Types
// -----------------------------------------------------------------------------

pub type DongTaffyNode = u64;
const INVALID_NODE: DongTaffyNode = 0;

#[repr(u32)]
#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub enum DongTaffyResult {
    Ok = 0,
    ErrNullPtr = 1,
    ErrInvalidNode = 2,
    ErrIndexOutOfBounds = 3,
    ErrNotAChild = 4,
    ErrCycle = 5,
    ErrDuplicateChild = 6,
    ErrTaffy = 7,
}

#[repr(u32)]
#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub enum DongTaffyAvailableSpaceKind {
    Definite = 0,
    MinContent = 1,
    MaxContent = 2,
}

#[repr(C)]
#[derive(Copy, Clone, Debug, Default)]
pub struct DongTaffyPoint {
    pub x: f32,
    pub y: f32,
}

#[repr(C)]
#[derive(Copy, Clone, Debug, Default)]
pub struct DongTaffySize {
    pub width: f32,
    pub height: f32,
}

#[repr(C)]
#[derive(Copy, Clone, Debug, Default)]
pub struct DongTaffyRect {
    pub left: f32,
    pub right: f32,
    pub top: f32,
    pub bottom: f32,
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct DongTaffyLength {
    pub kind: u8,
    pub _pad: [u8; 3],
    pub value: f32,
}

impl DongTaffyLength {
    const AUTO: Self = Self {
        kind: 0,
        _pad: [0; 3],
        value: 0.0,
    };
    const ZERO: Self = Self {
        kind: 1,
        _pad: [0; 3],
        value: 0.0,
    };
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct DongTaffySizeLength {
    pub width: DongTaffyLength,
    pub height: DongTaffyLength,
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct DongTaffyRectLength {
    pub left: DongTaffyLength,
    pub right: DongTaffyLength,
    pub top: DongTaffyLength,
    pub bottom: DongTaffyLength,
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct DongTaffyTrackBound {
    pub kind: u8,
    pub _pad: [u8; 3],
    pub value: f32,
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct DongTaffyTrackSizing {
    pub min: DongTaffyTrackBound,
    pub max: DongTaffyTrackBound,
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct DongTaffyGridTemplateComponent {
    pub kind: u8,
    pub _pad: u8,
    pub repeat_count: u16,
    pub _pad2: u32,
    pub single: DongTaffyTrackSizing,
    pub tracks: *const DongTaffyTrackSizing,
    pub track_count: usize,
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct DongTaffyGridPlacement {
    pub kind: u8,
    pub _pad: u8,
    pub value: i16,
}

impl DongTaffyGridPlacement {
    const AUTO: Self = Self {
        kind: 0,
        _pad: 0,
        value: 0,
    };
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct DongTaffyGridLine {
    pub start: DongTaffyGridPlacement,
    pub end: DongTaffyGridPlacement,
}

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct DongTaffyStyle {
    pub display: u8,
    pub box_sizing: u8,
    pub overflow_x: u8,
    pub overflow_y: u8,
    pub position: u8,
    pub flex_direction: u8,
    pub flex_wrap: u8,
    pub grid_auto_flow: u8,
    pub align_items: u8,
    pub align_self: u8,
    pub align_content: u8,
    pub justify_items: u8,
    pub justify_self: u8,
    pub justify_content: u8,
    pub item_is_replaced: u8,
    pub _reserved: u8,

    pub scrollbar_width: f32,
    pub aspect_ratio: f32,
    pub flex_grow: f32,
    pub flex_shrink: f32,

    pub flex_basis: DongTaffyLength,
    pub size: DongTaffySizeLength,
    pub min_size: DongTaffySizeLength,
    pub max_size: DongTaffySizeLength,
    pub inset: DongTaffyRectLength,
    pub margin: DongTaffyRectLength,
    pub padding: DongTaffyRectLength,
    pub border: DongTaffyRectLength,
    pub gap: DongTaffySizeLength,

    pub grid_row: DongTaffyGridLine,
    pub grid_column: DongTaffyGridLine,

    pub grid_template_columns: *const DongTaffyGridTemplateComponent,
    pub grid_template_columns_len: usize,
    pub grid_template_rows: *const DongTaffyGridTemplateComponent,
    pub grid_template_rows_len: usize,
    pub grid_auto_columns: *const DongTaffyTrackSizing,
    pub grid_auto_columns_len: usize,
    pub grid_auto_rows: *const DongTaffyTrackSizing,
    pub grid_auto_rows_len: usize,
}

#[repr(C)]
#[derive(Copy, Clone, Debug, Default)]
pub struct DongTaffyLayout {
    pub order: u32,
    pub location: DongTaffyPoint,
    pub size: DongTaffySize,
    pub content_size: DongTaffySize,
    pub scroll_size: DongTaffySize,
    pub scrollbar_size: DongTaffySize,
    pub margin: DongTaffyRect,
    pub padding: DongTaffyRect,
    pub border: DongTaffyRect,
}

pub type DongTaffyMeasureFn = Option<
    unsafe extern "C" fn(
        node_context: *mut c_void,
        known_w: f32,
        known_h: f32,
        avail_w: f32,
        avail_h: f32,
        w_kind: DongTaffyAvailableSpaceKind,
        h_kind: DongTaffyAvailableSpaceKind,
        out_size: *mut DongTaffySize,
    ),
>;

pub type DongTaffyBaselineFn = Option<
    unsafe extern "C" fn(
        node_context: *mut c_void,
        measured_width: f32,
        measured_height: f32,
    ) -> f32,
>;

// Compile-time ABI layout verification matching dong_taffy.h
const _: () = {
    assert!(size_of::<DongTaffyLength>() == 8);
    assert!(size_of::<DongTaffyTrackBound>() == 8);
    assert!(size_of::<DongTaffyTrackSizing>() == 16);
    assert!(size_of::<DongTaffyGridPlacement>() == 4);
    assert!(size_of::<DongTaffyGridLine>() == 8);
    assert!(size_of::<DongTaffyGridTemplateComponent>() == if size_of::<usize>() == 8 { 40 } else { 32 });
    assert!(size_of::<DongTaffyStyle>() == if size_of::<usize>() == 8 { 312 } else { 280 });
    assert!(size_of::<DongTaffyLayout>() == 92);
    assert!(size_of::<DongTaffyAvailableSpaceKind>() == 4);
    assert!(align_of::<DongTaffyStyle>() == align_of::<usize>());
};

// -----------------------------------------------------------------------------
// Generational Handle Arena Wrapper
// -----------------------------------------------------------------------------

struct Slot {
    generation: u32,
    taffy_id: Option<NodeId>,
}

pub struct DongTaffyTree {
    tree: TaffyTree<*mut c_void>,
    slots: Vec<Slot>,
    free_list: Vec<u32>,
    measure_fn: DongTaffyMeasureFn,
    baseline_fn: DongTaffyBaselineFn,
}

#[inline]
fn pack_handle(index: u32, generation: u32) -> DongTaffyNode {
    ((generation as u64) << 32) | (index as u64)
}

#[inline]
fn unpack_handle(handle: DongTaffyNode) -> Option<(usize, u32)> {
    if handle == INVALID_NODE {
        return None;
    }
    let generation = (handle >> 32) as u32;
    if generation == 0 {
        return None;
    }
    let index = (handle & 0xFFFF_FFFF) as usize;
    Some((index, generation))
}

#[inline]
fn next_generation(generation: u32) -> u32 {
    let next = generation.wrapping_add(1);
    if next == 0 { 1 } else { next }
}

impl DongTaffyTree {
    fn new() -> Self {
        Self {
            tree: TaffyTree::new(),
            slots: Vec::new(),
            free_list: Vec::new(),
            measure_fn: None,
            baseline_fn: None,
        }
    }

    fn alloc_slot(&mut self, taffy_id: NodeId) -> Option<DongTaffyNode> {
        if let Some(idx) = self.free_list.pop() {
            let slot = &mut self.slots[idx as usize];
            slot.taffy_id = Some(taffy_id);
            Some(pack_handle(idx, slot.generation))
        } else {
            let idx = u32::try_from(self.slots.len()).ok()?;
            let generation = 1u32;
            self.slots.push(Slot {
                generation,
                taffy_id: Some(taffy_id),
            });
            Some(pack_handle(idx, generation))
        }
    }

    fn resolve(&self, handle: DongTaffyNode) -> Option<NodeId> {
        let (idx, generation) = unpack_handle(handle)?;
        let slot = self.slots.get(idx)?;
        if slot.generation == generation {
            slot.taffy_id
        } else {
            None
        }
    }

    fn invalidate_slot(&mut self, handle: DongTaffyNode) -> Option<NodeId> {
        let (idx, generation) = unpack_handle(handle)?;
        let slot = self.slots.get_mut(idx)?;
        if slot.generation != generation {
            return None;
        }
        let id = slot.taffy_id.take()?;
        slot.generation = next_generation(slot.generation);
        self.free_list.push(idx as u32);
        Some(id)
    }

    fn is_same_or_ancestor(&self, possible_ancestor: NodeId, mut node: NodeId) -> bool {
        loop {
            if node == possible_ancestor {
                return true;
            }
            match self.tree.parent(node) {
                Some(parent) => node = parent,
                None => return false,
            }
        }
    }

    fn clear(&mut self) {
        self.tree.clear();
        self.free_list.clear();
        for (idx, slot) in self.slots.iter_mut().enumerate() {
            if slot.taffy_id.take().is_some() {
                slot.generation = next_generation(slot.generation);
            }
            self.free_list.push(idx as u32);
        }
    }

    fn compute_layout_internal(
        &mut self,
        root: DongTaffyNode,
        avail_w: f32,
        avail_h: f32,
        measure_fn: DongTaffyMeasureFn,
    ) -> DongTaffyResult {
        let Some(root_id) = self.resolve(root) else {
            return DongTaffyResult::ErrInvalidNode;
        };

        let available = Size {
            width: float_to_available_space(avail_w),
            height: float_to_available_space(avail_h),
        };

        let baseline_fn = self.baseline_fn;
        let res = self.tree.compute_layout_with_measure(
            root_id,
            available,
            |inputs, _node_id, node_context, style| {
                let ctx_ptr: *mut c_void = node_context.map(|c| *c).unwrap_or(ptr::null_mut());
                let mut output = taffy::compute_leaf_layout(
                    inputs,
                    style,
                    |_, _| 0.0,
                    |known_dimensions, available_space| {
                        let Some(cb) = measure_fn else {
                            return Size::ZERO;
                        };
                        if ctx_ptr.is_null() {
                            return Size::ZERO;
                        }
                        let (avail_w_val, w_kind) = available_to_c(available_space.width);
                        let (avail_h_val, h_kind) = available_to_c(available_space.height);
                        let known_w = known_dimensions.width.unwrap_or(f32::NAN);
                        let known_h = known_dimensions.height.unwrap_or(f32::NAN);
                        let mut out = DongTaffySize {
                            width: 0.0,
                            height: 0.0,
                        };
                        unsafe {
                            cb(
                                ctx_ptr,
                                known_w,
                                known_h,
                                avail_w_val,
                                avail_h_val,
                                w_kind,
                                h_kind,
                                &mut out,
                            );
                        }
                        Size {
                            width: sanitize_non_neg(out.width),
                            height: sanitize_non_neg(out.height),
                        }
                    },
                );
                if let Some(bfn) = baseline_fn {
                    if !ctx_ptr.is_null() {
                        let bl = unsafe { bfn(ctx_ptr, output.size.width, output.size.height) };
                        if bl.is_finite() && bl >= 0.0 {
                            output.baselines.first = Some(bl);
                            output.baselines.last = Some(bl);
                        }
                    }
                }
                output
            },
        );

        map_taffy_result(res)
    }
}

// -----------------------------------------------------------------------------
// Conversion Helpers
// -----------------------------------------------------------------------------

#[inline]
fn sanitize_finite(v: f32) -> f32 {
    if v.is_finite() { v } else { 0.0 }
}

#[inline]
fn sanitize_non_neg(v: f32) -> f32 {
    if v.is_finite() && v >= 0.0 { v } else { 0.0 }
}

#[inline]
fn float_to_available_space(v: f32) -> AvailableSpace {
    if v.is_finite() {
        AvailableSpace::Definite(if v < 0.0 { 0.0 } else { v })
    } else if v.is_infinite() && v.is_sign_negative() {
        AvailableSpace::MinContent
    } else {
        AvailableSpace::MaxContent
    }
}

#[inline]
fn available_to_c(space: AvailableSpace) -> (f32, DongTaffyAvailableSpaceKind) {
    match space {
        AvailableSpace::Definite(v) => (v, DongTaffyAvailableSpaceKind::Definite),
        AvailableSpace::MinContent => (0.0, DongTaffyAvailableSpaceKind::MinContent),
        AvailableSpace::MaxContent => (0.0, DongTaffyAvailableSpaceKind::MaxContent),
    }
}

#[inline]
fn map_taffy_result<T>(res: Result<T, TaffyError>) -> DongTaffyResult {
    match res {
        Ok(_) => DongTaffyResult::Ok,
        Err(TaffyError::ChildIndexOutOfBounds { .. }) => DongTaffyResult::ErrIndexOutOfBounds,
        Err(TaffyError::InvalidParentNode(_))
        | Err(TaffyError::InvalidChildNode(_))
        | Err(TaffyError::InvalidInputNode(_)) => DongTaffyResult::ErrInvalidNode,
    }
}

#[inline]
fn convert_display(v: u8) -> Display {
    match v {
        1 => Display::Block,
        2 => Display::Grid,
        3 => Display::FlowRoot,
        4 => Display::None,
        _ => Display::Flex,
    }
}

#[inline]
fn convert_box_sizing(v: u8) -> BoxSizing {
    match v {
        1 => BoxSizing::ContentBox,
        _ => BoxSizing::BorderBox,
    }
}

#[inline]
fn convert_overflow(v: u8) -> Overflow {
    match v {
        1 => Overflow::Clip,
        2 => Overflow::Hidden,
        3 => Overflow::Scroll,
        _ => Overflow::Visible,
    }
}

#[inline]
fn convert_position(v: u8) -> Position {
    match v {
        1 => Position::Relative,
        2 => Position::Absolute,
        3 => Position::Fixed,
        4 => Position::Sticky,
        _ => Position::Static,
    }
}

#[inline]
fn convert_flex_direction(v: u8) -> FlexDirection {
    match v {
        1 => FlexDirection::Column,
        2 => FlexDirection::RowReverse,
        3 => FlexDirection::ColumnReverse,
        _ => FlexDirection::Row,
    }
}

#[inline]
fn convert_flex_wrap(v: u8) -> FlexWrap {
    match v {
        1 => FlexWrap::Wrap,
        2 => FlexWrap::WrapReverse,
        _ => FlexWrap::NoWrap,
    }
}

#[inline]
fn convert_grid_auto_flow(v: u8) -> GridAutoFlow {
    match v {
        1 => GridAutoFlow::Column,
        2 => GridAutoFlow::RowDense,
        3 => GridAutoFlow::ColumnDense,
        _ => GridAutoFlow::Row,
    }
}

#[inline]
fn convert_align_items(v: u8) -> AlignItems {
    match v {
        1 => AlignItems::START,
        2 => AlignItems::END,
        3 => AlignItems::FLEX_START,
        4 => AlignItems::FLEX_END,
        5 => AlignItems::SELF_START,
        6 => AlignItems::SELF_END,
        7 => AlignItems::CENTER,
        8 => AlignItems::BASELINE,
        9 => AlignItems::STRETCH,
        _ => AlignItems::NORMAL,
    }
}

#[inline]
fn convert_align_self(v: u8) -> Option<AlignSelf> {
    match v {
        1 => Some(AlignSelf::START),
        2 => Some(AlignSelf::END),
        3 => Some(AlignSelf::FLEX_START),
        4 => Some(AlignSelf::FLEX_END),
        5 => Some(AlignSelf::SELF_START),
        6 => Some(AlignSelf::SELF_END),
        7 => Some(AlignSelf::CENTER),
        8 => Some(AlignSelf::BASELINE),
        9 => Some(AlignSelf::STRETCH),
        10 => Some(AlignSelf::NORMAL),
        _ => None,
    }
}

#[inline]
fn convert_align_content(v: u8) -> AlignContent {
    match v {
        1 => AlignContent::START,
        2 => AlignContent::END,
        3 => AlignContent::FLEX_START,
        4 => AlignContent::FLEX_END,
        5 => AlignContent::CENTER,
        6 => AlignContent::STRETCH,
        7 => AlignContent::SPACE_BETWEEN,
        8 => AlignContent::SPACE_EVENLY,
        9 => AlignContent::SPACE_AROUND,
        _ => AlignContent::NORMAL,
    }
}

#[inline]
unsafe fn slice_from_raw_checked<'a, T>(ptr: *const T, len: usize) -> Option<&'a [T]> {
    if len == 0 {
        return Some(&[]);
    }
    let elem_size = size_of::<T>();
    if ptr.is_null() || elem_size == 0 || len > (isize::MAX as usize) / elem_size {
        return None;
    }
    Some(unsafe { slice::from_raw_parts(ptr, len) })
}

#[inline]
fn convert_non_neg_dimension(l: DongTaffyLength) -> Dimension {
    match l.kind {
        1 => Dimension::length(sanitize_non_neg(l.value)),
        2 => Dimension::percent(sanitize_non_neg(l.value)),
        3 => Dimension::min_content(),
        4 => Dimension::max_content(),
        5 => Dimension::fit_content_px(sanitize_non_neg(l.value)),
        6 => Dimension::fit_content_percent(sanitize_non_neg(l.value)),
        7 => Dimension::fit_content(),
        8 => Dimension::stretch(),
        _ => Dimension::auto(),
    }
}

#[inline]
fn convert_length_percentage_auto(l: DongTaffyLength) -> LengthPercentageAuto {
    match l.kind {
        1 => LengthPercentageAuto::length(sanitize_finite(l.value)),
        2 => LengthPercentageAuto::percent(sanitize_finite(l.value)),
        _ => LengthPercentageAuto::auto(),
    }
}

#[inline]
fn convert_non_neg_length_percentage_auto(l: DongTaffyLength) -> LengthPercentageAuto {
    match l.kind {
        1 => LengthPercentageAuto::length(sanitize_non_neg(l.value)),
        2 => LengthPercentageAuto::percent(sanitize_non_neg(l.value)),
        _ => LengthPercentageAuto::auto(),
    }
}

#[inline]
fn convert_non_neg_length_percentage(l: DongTaffyLength) -> LengthPercentage {
    match l.kind {
        1 => LengthPercentage::length(sanitize_non_neg(l.value)),
        2 => LengthPercentage::percent(sanitize_non_neg(l.value)),
        _ => LengthPercentage::length(0.0),
    }
}

#[inline]
fn convert_min_track(b: DongTaffyTrackBound) -> MinTrackSizingFunction {
    match b.kind {
        1 => MinTrackSizingFunction::length(sanitize_non_neg(b.value)),
        2 => MinTrackSizingFunction::percent(sanitize_non_neg(b.value)),
        4 => MinTrackSizingFunction::min_content(),
        5 => MinTrackSizingFunction::max_content(),
        // Auto, FR, fit-content(*) are invalid as min tracks -> auto per CSS/Taffy
        _ => MinTrackSizingFunction::auto(),
    }
}

#[inline]
fn convert_max_track(b: DongTaffyTrackBound) -> MaxTrackSizingFunction {
    match b.kind {
        1 => MaxTrackSizingFunction::length(sanitize_non_neg(b.value)),
        2 => MaxTrackSizingFunction::percent(sanitize_non_neg(b.value)),
        3 => MaxTrackSizingFunction::fr(sanitize_non_neg(b.value)),
        4 => MaxTrackSizingFunction::min_content(),
        5 => MaxTrackSizingFunction::max_content(),
        6 => MaxTrackSizingFunction::fit_content_px(sanitize_non_neg(b.value)),
        7 => MaxTrackSizingFunction::fit_content_percent(sanitize_non_neg(b.value)),
        _ => MaxTrackSizingFunction::auto(),
    }
}

#[inline]
fn convert_track(t: DongTaffyTrackSizing) -> TrackSizingFunction {
    TrackSizingFunction {
        min: convert_min_track(t.min),
        max: convert_max_track(t.max),
    }
}

#[inline]
fn convert_placement(p: DongTaffyGridPlacement) -> GridPlacement {
    match p.kind {
        1 => {
            // CSS line 0 is invalid; map to Auto to avoid unexpected placement
            if p.value == 0 {
                GridPlacement::Auto
            } else {
                GridPlacement::Line(p.value.into())
            }
        }
        2 => {
            let span = if p.value <= 0 { 1u16 } else { p.value as u16 };
            GridPlacement::Span(span)
        }
        _ => GridPlacement::Auto,
    }
}

unsafe fn convert_template_tracks(
    ptr: *const DongTaffyGridTemplateComponent,
    len: usize,
) -> Vec<GridTemplateComponent<String>> {
    let Some(slice) = (unsafe { slice_from_raw_checked(ptr, len) }) else {
        return Vec::new();
    };
    let mut out = Vec::with_capacity(slice.len());
    for comp in slice {
        match comp.kind {
            0 => out.push(GridTemplateComponent::Single(convert_track(comp.single))),
            1 | 2 | 3 => {
                // Invalid repeat() invalidates the entire track list per CSS Grid spec.
                let Some(raw_tracks) =
                    (unsafe { slice_from_raw_checked(comp.tracks, comp.track_count) })
                else {
                    return Vec::new();
                };
                if raw_tracks.is_empty() {
                    return Vec::new();
                }
                let count = match comp.kind {
                    1 => {
                        if comp.repeat_count == 0 {
                            return Vec::new();
                        }
                        RepetitionCount::Count(comp.repeat_count)
                    }
                    2 => RepetitionCount::AutoFill,
                    _ => RepetitionCount::AutoFit,
                };
                let tracks: Vec<TrackSizingFunction> =
                    raw_tracks.iter().copied().map(convert_track).collect();
                out.push(GridTemplateComponent::Repeat(GridTemplateRepetition {
                    count,
                    tracks,
                    line_names: Vec::new(),
                }));
            }
            _ => return Vec::new(),
        }
    }
    out
}

unsafe fn convert_auto_tracks(
    ptr: *const DongTaffyTrackSizing,
    len: usize,
) -> Vec<TrackSizingFunction> {
    let Some(slice) = (unsafe { slice_from_raw_checked(ptr, len) }) else {
        return Vec::new();
    };
    slice.iter().copied().map(convert_track).collect()
}

unsafe fn convert_style(raw: &DongTaffyStyle) -> Style {
    let aspect_ratio = if raw.aspect_ratio.is_finite() && raw.aspect_ratio > 0.0 {
        Some(raw.aspect_ratio)
    } else {
        None
    };

    Style {
        display: convert_display(raw.display),
        item_is_table: false,
        item_is_replaced: raw.item_is_replaced != 0,
        item_is_compressible_replaced: false,
        box_sizing: convert_box_sizing(raw.box_sizing),
        overflow: Point {
            x: convert_overflow(raw.overflow_x),
            y: convert_overflow(raw.overflow_y),
        },
        scrollbar_width: sanitize_non_neg(raw.scrollbar_width),
        position: convert_position(raw.position),
        inset: Rect {
            left: convert_length_percentage_auto(raw.inset.left),
            right: convert_length_percentage_auto(raw.inset.right),
            top: convert_length_percentage_auto(raw.inset.top),
            bottom: convert_length_percentage_auto(raw.inset.bottom),
        },
        size: Size {
            width: convert_non_neg_dimension(raw.size.width),
            height: convert_non_neg_dimension(raw.size.height),
        },
        min_size: Size {
            width: convert_non_neg_length_percentage_auto(raw.min_size.width),
            height: convert_non_neg_length_percentage_auto(raw.min_size.height),
        },
        max_size: Size {
            width: convert_non_neg_length_percentage_auto(raw.max_size.width),
            height: convert_non_neg_length_percentage_auto(raw.max_size.height),
        },
        aspect_ratio,
        margin: Rect {
            left: convert_length_percentage_auto(raw.margin.left),
            right: convert_length_percentage_auto(raw.margin.right),
            top: convert_length_percentage_auto(raw.margin.top),
            bottom: convert_length_percentage_auto(raw.margin.bottom),
        },
        padding: Rect {
            left: convert_non_neg_length_percentage(raw.padding.left),
            right: convert_non_neg_length_percentage(raw.padding.right),
            top: convert_non_neg_length_percentage(raw.padding.top),
            bottom: convert_non_neg_length_percentage(raw.padding.bottom),
        },
        border: Rect {
            left: convert_non_neg_length_percentage(raw.border.left),
            right: convert_non_neg_length_percentage(raw.border.right),
            top: convert_non_neg_length_percentage(raw.border.top),
            bottom: convert_non_neg_length_percentage(raw.border.bottom),
        },
        align_items: convert_align_items(raw.align_items),
        align_self: convert_align_self(raw.align_self),
        justify_items: convert_align_items(raw.justify_items),
        justify_self: convert_align_self(raw.justify_self),
        align_content: convert_align_content(raw.align_content),
        justify_content: convert_align_content(raw.justify_content),
        gap: Size {
            width: convert_non_neg_length_percentage(raw.gap.width),
            height: convert_non_neg_length_percentage(raw.gap.height),
        },
        flex_direction: convert_flex_direction(raw.flex_direction),
        flex_wrap: convert_flex_wrap(raw.flex_wrap),
        flex_basis: convert_non_neg_dimension(raw.flex_basis),
        flex_grow: sanitize_non_neg(raw.flex_grow),
        flex_shrink: sanitize_non_neg(raw.flex_shrink),
        grid_template_columns: unsafe {
            convert_template_tracks(raw.grid_template_columns, raw.grid_template_columns_len)
        },
        grid_template_rows: unsafe {
            convert_template_tracks(raw.grid_template_rows, raw.grid_template_rows_len)
        },
        grid_auto_columns: unsafe {
            convert_auto_tracks(raw.grid_auto_columns, raw.grid_auto_columns_len)
        },
        grid_auto_rows: unsafe { convert_auto_tracks(raw.grid_auto_rows, raw.grid_auto_rows_len) },
        grid_auto_flow: convert_grid_auto_flow(raw.grid_auto_flow),
        grid_row: Line {
            start: convert_placement(raw.grid_row.start),
            end: convert_placement(raw.grid_row.end),
        },
        grid_column: Line {
            start: convert_placement(raw.grid_column.start),
            end: convert_placement(raw.grid_column.end),
        },
        ..Style::DEFAULT
    }
}

fn convert_layout(layout: &Layout) -> DongTaffyLayout {
    DongTaffyLayout {
        order: layout.order,
        location: DongTaffyPoint {
            x: layout.location.x,
            y: layout.location.y,
        },
        size: DongTaffySize {
            width: layout.size.width,
            height: layout.size.height,
        },
        content_size: DongTaffySize {
            width: layout.scrollable_overflow_rect.right(),
            height: layout.scrollable_overflow_rect.bottom(),
        },
        scroll_size: DongTaffySize {
            width: layout.scroll_width(),
            height: layout.scroll_height(),
        },
        scrollbar_size: DongTaffySize {
            width: layout.scrollbar_size.width,
            height: layout.scrollbar_size.height,
        },
        margin: DongTaffyRect {
            left: layout.margin.left,
            right: layout.margin.right,
            top: layout.margin.top,
            bottom: layout.margin.bottom,
        },
        padding: DongTaffyRect {
            left: layout.padding.left,
            right: layout.padding.right,
            top: layout.padding.top,
            bottom: layout.padding.bottom,
        },
        border: DongTaffyRect {
            left: layout.border.left,
            right: layout.border.right,
            top: layout.border.top,
            bottom: layout.border.bottom,
        },
    }
}

fn validate_children_slice(
    dt: &DongTaffyTree,
    parent_id: Option<NodeId>,
    raw_children: &[DongTaffyNode],
) -> Result<Vec<NodeId>, DongTaffyResult> {
    let mut ids = Vec::with_capacity(raw_children.len());
    let mut seen = BTreeSet::new();
    for &handle in raw_children {
        let Some(cid) = dt.resolve(handle) else {
            return Err(DongTaffyResult::ErrInvalidNode);
        };
        if !seen.insert(u64::from(cid)) {
            return Err(DongTaffyResult::ErrDuplicateChild);
        }
        if let Some(pid) = parent_id {
            if dt.is_same_or_ancestor(cid, pid) {
                return Err(DongTaffyResult::ErrCycle);
            }
        }
        ids.push(cid);
    }
    Ok(ids)
}

// -----------------------------------------------------------------------------
// Exported C ABI Functions
// -----------------------------------------------------------------------------

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_style_init(out_style: *mut DongTaffyStyle) {
    if out_style.is_null() {
        return;
    }
    let style = DongTaffyStyle {
        display: 0,
        box_sizing: 0,
        overflow_x: 0,
        overflow_y: 0,
        position: 0,
        flex_direction: 0,
        flex_wrap: 0,
        grid_auto_flow: 0,
        align_items: 0,
        align_self: 0,
        align_content: 0,
        justify_items: 0,
        justify_self: 0,
        justify_content: 0,
        item_is_replaced: 0,
        _reserved: 0,
        scrollbar_width: 0.0,
        aspect_ratio: f32::NAN,
        flex_grow: 0.0,
        flex_shrink: 1.0,
        flex_basis: DongTaffyLength::AUTO,
        size: DongTaffySizeLength {
            width: DongTaffyLength::AUTO,
            height: DongTaffyLength::AUTO,
        },
        min_size: DongTaffySizeLength {
            width: DongTaffyLength::AUTO,
            height: DongTaffyLength::AUTO,
        },
        max_size: DongTaffySizeLength {
            width: DongTaffyLength::AUTO,
            height: DongTaffyLength::AUTO,
        },
        inset: DongTaffyRectLength {
            left: DongTaffyLength::AUTO,
            right: DongTaffyLength::AUTO,
            top: DongTaffyLength::AUTO,
            bottom: DongTaffyLength::AUTO,
        },
        margin: DongTaffyRectLength {
            left: DongTaffyLength::ZERO,
            right: DongTaffyLength::ZERO,
            top: DongTaffyLength::ZERO,
            bottom: DongTaffyLength::ZERO,
        },
        padding: DongTaffyRectLength {
            left: DongTaffyLength::ZERO,
            right: DongTaffyLength::ZERO,
            top: DongTaffyLength::ZERO,
            bottom: DongTaffyLength::ZERO,
        },
        border: DongTaffyRectLength {
            left: DongTaffyLength::ZERO,
            right: DongTaffyLength::ZERO,
            top: DongTaffyLength::ZERO,
            bottom: DongTaffyLength::ZERO,
        },
        gap: DongTaffySizeLength {
            width: DongTaffyLength::ZERO,
            height: DongTaffyLength::ZERO,
        },
        grid_row: DongTaffyGridLine {
            start: DongTaffyGridPlacement::AUTO,
            end: DongTaffyGridPlacement::AUTO,
        },
        grid_column: DongTaffyGridLine {
            start: DongTaffyGridPlacement::AUTO,
            end: DongTaffyGridPlacement::AUTO,
        },
        grid_template_columns: ptr::null(),
        grid_template_columns_len: 0,
        grid_template_rows: ptr::null(),
        grid_template_rows_len: 0,
        grid_auto_columns: ptr::null(),
        grid_auto_columns_len: 0,
        grid_auto_rows: ptr::null(),
        grid_auto_rows_len: 0,
    };
    unsafe { ptr::write(out_style, style) };
}

#[unsafe(no_mangle)]
pub extern "C" fn dong_taffy_create() -> *mut DongTaffyTree {
    Box::into_raw(Box::new(DongTaffyTree::new()))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_destroy(tree: *mut DongTaffyTree) {
    if !tree.is_null() {
        unsafe { drop(Box::from_raw(tree)) };
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_clear(tree: *mut DongTaffyTree) {
    if let Some(dt) = unsafe { tree.as_mut() } {
        dt.clear();
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_set_rounding(tree: *mut DongTaffyTree, enabled: c_int) {
    if let Some(dt) = unsafe { tree.as_mut() } {
        if enabled != 0 {
            dt.tree.enable_rounding();
        } else {
            dt.tree.disable_rounding();
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_set_measure_fn(
    tree: *mut DongTaffyTree,
    measure_fn: DongTaffyMeasureFn,
) {
    if let Some(dt) = unsafe { tree.as_mut() } {
        dt.measure_fn = measure_fn;
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_set_baseline_fn(
    tree: *mut DongTaffyTree,
    baseline_fn: DongTaffyBaselineFn,
) {
    if let Some(dt) = unsafe { tree.as_mut() } {
        dt.baseline_fn = baseline_fn;
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_total_node_count(tree: *const DongTaffyTree) -> usize {
    match unsafe { tree.as_ref() } {
        Some(dt) => dt.tree.total_node_count(),
        None => 0,
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_new_leaf(
    tree: *mut DongTaffyTree,
    style: *const DongTaffyStyle,
) -> DongTaffyNode {
    unsafe { dong_taffy_new_leaf_with_context(tree, style, ptr::null_mut()) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_new_leaf_with_context(
    tree: *mut DongTaffyTree,
    style: *const DongTaffyStyle,
    node_context: *mut c_void,
) -> DongTaffyNode {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return INVALID_NODE;
    };
    let Some(raw_style) = (unsafe { style.as_ref() }) else {
        return INVALID_NODE;
    };
    let taffy_style = unsafe { convert_style(raw_style) };
    let res = if node_context.is_null() {
        dt.tree.new_leaf(taffy_style)
    } else {
        dt.tree.new_leaf_with_context(taffy_style, node_context)
    };
    let Ok(id) = res else {
        return INVALID_NODE;
    };
    match dt.alloc_slot(id) {
        Some(handle) => handle,
        None => {
            let _ = dt.tree.remove(id);
            INVALID_NODE
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_new_with_children(
    tree: *mut DongTaffyTree,
    style: *const DongTaffyStyle,
    children: *const DongTaffyNode,
    child_count: usize,
) -> DongTaffyNode {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return INVALID_NODE;
    };
    let Some(raw_style) = (unsafe { style.as_ref() }) else {
        return INVALID_NODE;
    };
    let Some(child_slice) = (unsafe { slice_from_raw_checked(children, child_count) }) else {
        return INVALID_NODE;
    };
    let Ok(child_ids) = validate_children_slice(dt, None, child_slice) else {
        return INVALID_NODE;
    };
    let taffy_style = unsafe { convert_style(raw_style) };
    // Detach children from any previous parent only after validation and style conversion.
    for &cid in &child_ids {
        if let Some(prev_parent) = dt.tree.parent(cid) {
            let _ = dt.tree.remove_child(prev_parent, cid);
        }
    }
    let Ok(id) = dt.tree.new_with_children(taffy_style, &child_ids) else {
        return INVALID_NODE;
    };
    match dt.alloc_slot(id) {
        Some(handle) => handle,
        None => {
            let _ = dt.tree.remove(id);
            INVALID_NODE
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_set_style(
    tree: *mut DongTaffyTree,
    node: DongTaffyNode,
    style: *const DongTaffyStyle,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(raw_style) = (unsafe { style.as_ref() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(node_id) = dt.resolve(node) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    let taffy_style = unsafe { convert_style(raw_style) };
    map_taffy_result(dt.tree.set_style(node_id, taffy_style))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_set_node_context(
    tree: *mut DongTaffyTree,
    node: DongTaffyNode,
    node_context: *mut c_void,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(node_id) = dt.resolve(node) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    let ctx = if node_context.is_null() {
        None
    } else {
        Some(node_context)
    };
    map_taffy_result(dt.tree.set_node_context(node_id, ctx))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_add_child(
    tree: *mut DongTaffyTree,
    parent: DongTaffyNode,
    child: DongTaffyNode,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(parent_id) = dt.resolve(parent) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    let Some(child_id) = dt.resolve(child) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    if dt.is_same_or_ancestor(child_id, parent_id) {
        return DongTaffyResult::ErrCycle;
    }
    if let Some(prev_parent) = dt.tree.parent(child_id) {
        if prev_parent == parent_id {
            return DongTaffyResult::ErrDuplicateChild;
        }
        let _ = dt.tree.remove_child(prev_parent, child_id);
    }
    map_taffy_result(dt.tree.add_child(parent_id, child_id))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_insert_child_at(
    tree: *mut DongTaffyTree,
    parent: DongTaffyNode,
    index: usize,
    child: DongTaffyNode,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(parent_id) = dt.resolve(parent) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    let Some(child_id) = dt.resolve(child) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    if dt.is_same_or_ancestor(child_id, parent_id) {
        return DongTaffyResult::ErrCycle;
    }
    let count = dt.tree.child_count(parent_id);
    if index > count {
        return DongTaffyResult::ErrIndexOutOfBounds;
    }
    if let Some(prev_parent) = dt.tree.parent(child_id) {
        if prev_parent == parent_id {
            return DongTaffyResult::ErrDuplicateChild;
        }
        let _ = dt.tree.remove_child(prev_parent, child_id);
    }
    map_taffy_result(dt.tree.insert_child_at_index(parent_id, index, child_id))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_remove_child(
    tree: *mut DongTaffyTree,
    parent: DongTaffyNode,
    child: DongTaffyNode,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(parent_id) = dt.resolve(parent) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    let Some(child_id) = dt.resolve(child) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    if dt.tree.parent(child_id) != Some(parent_id) {
        return DongTaffyResult::ErrNotAChild;
    }
    map_taffy_result(dt.tree.remove_child(parent_id, child_id))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_remove(
    tree: *mut DongTaffyTree,
    node: DongTaffyNode,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(node_id) = dt.invalidate_slot(node) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    map_taffy_result(dt.tree.remove(node_id))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_set_children(
    tree: *mut DongTaffyTree,
    parent: DongTaffyNode,
    children: *const DongTaffyNode,
    child_count: usize,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(parent_id) = dt.resolve(parent) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    if child_count > 0 && children.is_null() {
        return DongTaffyResult::ErrNullPtr;
    }
    let Some(child_slice) = (unsafe { slice_from_raw_checked(children, child_count) }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let child_ids = match validate_children_slice(dt, Some(parent_id), child_slice) {
        Ok(ids) => ids,
        Err(err) => return err,
    };
    map_taffy_result(dt.tree.set_children(parent_id, &child_ids))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_mark_dirty(
    tree: *mut DongTaffyTree,
    node: DongTaffyNode,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(node_id) = dt.resolve(node) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    map_taffy_result(dt.tree.mark_dirty(node_id))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_is_dirty(
    tree: *const DongTaffyTree,
    node: DongTaffyNode,
    out_dirty: *mut c_int,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_ref() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(out) = (unsafe { out_dirty.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(node_id) = dt.resolve(node) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    match dt.tree.dirty(node_id) {
        Ok(d) => {
            *out = if d { 1 } else { 0 };
            DongTaffyResult::Ok
        }
        Err(e) => map_taffy_result::<()>(Err(e)),
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_compute_layout(
    tree: *mut DongTaffyTree,
    root: DongTaffyNode,
    avail_w: f32,
    avail_h: f32,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let cb = dt.measure_fn;
    dt.compute_layout_internal(root, avail_w, avail_h, cb)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_compute_layout_with_measure(
    tree: *mut DongTaffyTree,
    root: DongTaffyNode,
    avail_w: f32,
    avail_h: f32,
    measure_fn: DongTaffyMeasureFn,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    dt.compute_layout_internal(root, avail_w, avail_h, measure_fn)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn dong_taffy_get_layout(
    tree: *const DongTaffyTree,
    node: DongTaffyNode,
    out_layout: *mut DongTaffyLayout,
) -> DongTaffyResult {
    let Some(dt) = (unsafe { tree.as_ref() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(out) = (unsafe { out_layout.as_mut() }) else {
        return DongTaffyResult::ErrNullPtr;
    };
    let Some(node_id) = dt.resolve(node) else {
        return DongTaffyResult::ErrInvalidNode;
    };
    match dt.tree.layout(node_id) {
        Ok(layout) => {
            *out = convert_layout(layout);
            DongTaffyResult::Ok
        }
        Err(e) => map_taffy_result::<()>(Err(e)),
    }
}
