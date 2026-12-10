use super::{App, Wallet, apps, load_saved, state_path, write_error};
use crate::menu::{draw_list, heading};
use ratatui::{
    Terminal,
    backend::TestBackend,
    layout::{Constraint, Layout, Rect},
    style::{Color, Stylize},
    widgets::{ListItem, Paragraph},
};
use std::{
    ffi::{CStr, CString, c_char, c_int, c_void},
    panic::{AssertUnwindSafe, catch_unwind},
    ptr,
};

const CELL_W: u32 = 10;
const CELL_H: u32 = 22;

pub struct Picker {
    apps: Vec<App>,
    wallet: Wallet,
    query: String,
    row: usize,
    output: String,
}
pub struct Choice {
    key: CString,
    argv: Vec<CString>,
    terminal: bool,
}
impl Picker {
    fn rows(&self) -> Vec<usize> {
        let query = self.query.to_lowercase();
        self.apps
            .iter()
            .enumerate()
            .filter(|(_, a)| {
                let name = a.name.to_lowercase();
                let command = a.argv.first().map_or(String::new(), |s| s.to_lowercase());
                query
                    .split_whitespace()
                    .all(|w| name.contains(w) || command.contains(w))
            })
            .map(|(i, _)| i)
            .collect()
    }
    fn choice(&self) -> Option<Choice> {
        let a = self.apps.get(*self.rows().get(self.row)?)?;
        Some(Choice {
            key: CString::new(a.selection_key()).ok()?,
            argv: a
                .launch_argv(self.wallet)
                .into_iter()
                .map(CString::new)
                .collect::<Result<_, _>>()
                .ok()?,
            terminal: a.terminal,
        })
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_picker_create(
    output: *const c_char,
    hidden: *const c_char,
    err: *mut *mut c_char,
) -> *mut Picker {
    if !err.is_null() {
        unsafe { *err = ptr::null_mut() };
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let output = unsafe { CStr::from_ptr(output) }
            .to_string_lossy()
            .into_owned();
        let hidden = unsafe { CStr::from_ptr(hidden) }.to_string_lossy();
        let apps = apps::discover()
            .into_iter()
            .filter(|a| !hidden.lines().any(|k| a.matches_key(k)))
            .collect();
        let wallet = load_saved(&state_path().map_err(|e| e.to_string())?)
            .map_err(|e| e.to_string())?
            .wallet;
        Ok::<_, String>(Picker {
            apps,
            wallet,
            query: String::new(),
            row: 0,
            output,
        })
    }));
    match result {
        Ok(Ok(p)) => Box::into_raw(Box::new(p)),
        Ok(Err(e)) => {
            unsafe { write_error(err, e) };
            ptr::null_mut()
        }
        Err(_) => {
            unsafe { write_error(err, "picker initialization panicked".into()) };
            ptr::null_mut()
        }
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_picker_destroy(p: *mut Picker) {
    if !p.is_null() {
        drop(unsafe { Box::from_raw(p) });
    }
}
// 0 no change, 1 redraw, 2 select, 3 cancel. Key is XKB keysym, text is Unicode scalar.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_picker_key(p: *mut Picker, key: u32, text: u32, ctrl: bool) -> c_int {
    let p = unsafe { &mut *p };
    let n = p.rows().len();
    match key {
        0xff1b => return 3,
        0xff0d | 0xff8d => return if n > 0 { 2 } else { 0 },
        0xff52 => p.row = p.row.saturating_sub(1),
        0xff54 => p.row = (p.row + 1).min(n.saturating_sub(1)),
        0xff50 => p.row = 0,
        0xff57 => p.row = n.saturating_sub(1),
        0xff08 => {
            p.query.pop();
            p.row = 0;
        }
        _ if ctrl && (key == 117 || key == 85) => {
            p.query.clear();
            p.row = 0;
        }
        _ if !ctrl => {
            if let Some(c) = char::from_u32(text).filter(|c| !c.is_control()) {
                if p.query.chars().count() < 128 {
                    p.query.push(c);
                    p.row = 0;
                }
            } else {
                return 0;
            }
        }
        _ => return 0,
    }
    1
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_picker_choice(p: *const Picker) -> *mut Choice {
    unsafe { &*p }
        .choice()
        .map_or(ptr::null_mut(), |c| Box::into_raw(Box::new(c)))
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_choice_key(c: *const Choice) -> *const c_char {
    unsafe { &*c }.key.as_ptr()
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_choice_terminal(c: *const Choice) -> bool {
    unsafe { &*c }.terminal
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_choice_argc(c: *const Choice) -> usize {
    unsafe { &*c }.argv.len()
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_choice_arg(c: *const Choice, i: usize) -> *const c_char {
    unsafe { &*c }.argv[i].as_ptr()
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_choice_destroy(c: *mut Choice) {
    if !c.is_null() {
        drop(unsafe { Box::from_raw(c) });
    }
}

// Rasterize the Ratatui cell buffer with Pango font fallback and Cairo ARGB32.
// C owns the destination memory; this function never retains its pointer.
#[link(name = "cairo")]
unsafe extern "C" {
    fn cairo_image_surface_create_for_data(
        data: *mut u8,
        format: c_int,
        w: c_int,
        h: c_int,
        stride: c_int,
    ) -> *mut c_void;
    fn cairo_surface_status(s: *mut c_void) -> c_int;
    fn cairo_surface_flush(s: *mut c_void);
    fn cairo_surface_destroy(s: *mut c_void);
    fn cairo_create(s: *mut c_void) -> *mut c_void;
    fn cairo_destroy(c: *mut c_void);
    fn cairo_set_source_rgb(c: *mut c_void, r: f64, g: f64, b: f64);
    fn cairo_rectangle(c: *mut c_void, x: f64, y: f64, w: f64, h: f64);
    fn cairo_fill(c: *mut c_void);
    fn cairo_move_to(c: *mut c_void, x: f64, y: f64);
}
#[link(name = "pangocairo-1.0")]
unsafe extern "C" {
    fn pango_cairo_create_layout(c: *mut c_void) -> *mut c_void;
    fn pango_cairo_show_layout(c: *mut c_void, l: *mut c_void);
}
#[link(name = "pango-1.0")]
unsafe extern "C" {
    fn pango_font_description_from_string(s: *const c_char) -> *mut c_void;
    fn pango_font_description_set_absolute_size(d: *mut c_void, size: f64);
    fn pango_layout_set_font_description(l: *mut c_void, d: *const c_void);
    fn pango_font_description_free(d: *mut c_void);
    fn pango_layout_set_text(l: *mut c_void, s: *const c_char, len: c_int);
    fn pango_layout_get_pixel_size(l: *mut c_void, w: *mut c_int, h: *mut c_int);
}
#[link(name = "gobject-2.0")]
unsafe extern "C" {
    fn g_object_unref(p: *mut c_void);
}
fn color(c: Color, bg: bool) -> (f64, f64, f64) {
    match c {
        Color::Reset if bg => (0.055, 0.073, 0.10),
        Color::Reset | Color::White => (0.90, 0.93, 0.96),
        Color::Black => (0.04, 0.06, 0.08),
        Color::Cyan | Color::LightCyan => (0.30, 0.84, 0.90),
        Color::DarkGray => (0.40, 0.46, 0.52),
        Color::Gray => (0.65, 0.70, 0.76),
        Color::Yellow => (0.95, 0.81, 0.35),
        Color::Rgb(r, g, b) => (r as f64 / 255., g as f64 / 255., b as f64 / 255.),
        _ => (0.8, 0.8, 0.8),
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cage_picker_render(
    p: *const Picker,
    data: *mut u8,
    w: u32,
    h: u32,
    stride: u32,
) -> bool {
    if p.is_null() || data.is_null() || w < 100 || h < 110 {
        return false;
    }
    catch_unwind(AssertUnwindSafe(|| {
        let p = unsafe { &*p };
        let cols = (w / CELL_W).min(100) as u16;
        let lines = (h / CELL_H).min(40) as u16;
        let mut terminal = Terminal::new(TestBackend::new(cols, lines)).unwrap();
        let rows = p.rows();
        if terminal
            .draw(|f| {
                let [title, search, list, help] = Layout::vertical([
                    Constraint::Length(2),
                    Constraint::Length(2),
                    Constraint::Min(1),
                    Constraint::Length(1),
                ])
                .areas(Rect::new(0, 0, cols, lines));
                f.render_widget(
                    Paragraph::new(heading(format!("为 {} 选择应用", p.output))),
                    title,
                );
                f.render_widget(
                    Paragraph::new(format!(" 搜索  ›  {}_", p.query)).fg(Color::Cyan),
                    search,
                );
                draw_list(
                    f,
                    list,
                    rows.iter()
                        .map(|i| ListItem::new(format!(" {}", p.apps[*i].name)))
                        .collect(),
                    (!rows.is_empty()).then_some(p.row),
                );
                f.render_widget(
                    Paragraph::new(" ↑↓ 选择   Enter 启动   Esc 留空").fg(Color::Gray),
                    help,
                );
            })
            .is_err()
        {
            return false;
        }
        let buffer = terminal.backend().buffer();
        unsafe {
            let s = cairo_image_surface_create_for_data(
                data,
                0,
                w as c_int,
                h as c_int,
                stride as c_int,
            );
            if cairo_surface_status(s) != 0 {
                cairo_surface_destroy(s);
                return false;
            }
            let cr = cairo_create(s);
            let layout = pango_cairo_create_layout(cr);
            let font = pango_font_description_from_string(c"monospace".as_ptr());
            pango_font_description_set_absolute_size(font, 16. * 1024.);
            pango_layout_set_font_description(layout, font);
            pango_font_description_free(font);
            let (r, g, b) = color(Color::Reset, true);
            cairo_set_source_rgb(cr, r, g, b);
            cairo_rectangle(cr, 0., 0., w as f64, h as f64);
            cairo_fill(cr);
            let ox = (w - cols as u32 * CELL_W) / 2;
            let oy = (h - lines as u32 * CELL_H) / 2;
            for y in 0..lines {
                for x in 0..cols {
                    let cell = &buffer[(x, y)];
                    if cell.bg != Color::Reset {
                        let (r, g, b) = color(cell.bg, true);
                        cairo_set_source_rgb(cr, r, g, b);
                        cairo_rectangle(
                            cr,
                            (ox + x as u32 * CELL_W) as f64,
                            (oy + y as u32 * CELL_H) as f64,
                            CELL_W as f64,
                            CELL_H as f64,
                        );
                        cairo_fill(cr);
                    }
                }
            }
            for y in 0..lines {
                for x in 0..cols {
                    let cell = &buffer[(x, y)];
                    let sym = cell.symbol();
                    if sym.trim().is_empty() {
                        continue;
                    }
                    pango_layout_set_text(layout, sym.as_ptr().cast(), sym.len() as c_int);
                    let mut th = 0;
                    pango_layout_get_pixel_size(layout, ptr::null_mut(), &mut th);
                    let (r, g, b) = color(cell.fg, false);
                    cairo_set_source_rgb(cr, r, g, b);
                    cairo_move_to(
                        cr,
                        (ox + x as u32 * CELL_W) as f64,
                        (oy + y as u32 * CELL_H) as f64 + (CELL_H as f64 - th as f64) / 2.,
                    );
                    pango_cairo_show_layout(cr, layout);
                }
            }
            g_object_unref(layout);
            cairo_destroy(cr);
            cairo_surface_flush(s);
            cairo_surface_destroy(s);
        }
        true
    }))
    .unwrap_or(false)
}
