//! `eframe` for bare-metal NovaOS.
//!
//! Upstream `eframe` is a windowing framework: it owns an event loop (winit), a
//! renderer (glow or wgpu) and the OS surface the app draws on.  An NVP program
//! has none of that — the NovaOS window manager hands the program a
//! framebuffer through the NVP ABI, and `runner-nvp` drives egui itself.
//!
//! The applications built here (PdfCraft, GridCraft, DeckCraft, WordCraft) are
//! written against `eframe`'s *shape*: they implement [`App`] (`logic`, `ui`,
//! `save`, `on_exit`, `raw_input_hook`) and take a [`Frame`] in `ui`.  That
//! shape is what this crate provides, with the windowing removed:
//!
//! * [`Frame`] exists but carries no window, GL context or wgpu state; the
//!   window-handle traits report "not supported", so anything that would talk to
//!   a real window is a no-op instead of a crash.
//! * [`run_native`] cannot open a window and returns [`Error::NoWindowSystem`];
//!   `runner-nvp` runs the UI through `egui::Context::run_ui` instead.
//! * [`storage_dir`] points at the program's own directory in the ESP.
//!
//! Nothing else is emulated: an app that truly needs a GPU surface must not run
//! on this target, and it will fail loudly rather than silently misdraw.

use std::path::PathBuf;

pub use egui;

pub mod glow {
    /// Stand-in for the OpenGL context. Nothing can be drawn with it: the
    /// NovaOS backend paints egui's shapes through the NVP ABI.
    #[derive(Debug)]
    pub struct Context;
}

pub mod wgpu {
    /// The GPU backends eframe can start. Reported only so `Backend::Metal`
    /// comparisons type-check; no adapter is ever created here.
    #[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
    pub enum Backend {
        Metal,
        Vulkan,
        Dx12,
        Gl,
        BrowserWebGpu,
    }

    #[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
    pub enum PowerPreference {
        None,
        LowPower,
        HighPerformance,
    }
}

/// Custom data the app persists between runs.
pub trait Storage {
    fn get_string(&self, key: &str) -> Option<String>;
    fn set_string(&mut self, key: &str, value: String);
    fn flush(&mut self);
}

/// What the integration reports about the environment.
#[derive(Clone, Debug, Default)]
pub struct IntegrationInfo {
    /// Seconds of CPU used by the previous frame, `None` on the first one.
    pub cpu_usage: Option<f32>,
}

impl IntegrationInfo {
    fn mock() -> Self {
        Self { cpu_usage: None }
    }
}

/// Information about the integration, handed to the app creator.
pub struct CreationContext<'s> {
    pub egui_ctx: egui::Context,
    pub integration_info: IntegrationInfo,
    pub storage: Option<&'s dyn Storage>,
    pub gl: Option<std::sync::Arc<glow::Context>>,
}

/// The root window's handle, as `App::ui` sees it.
///
/// On NovaOS the program owns no window: the window manager composites the
/// framebuffer this program presents.  The handle traits therefore report
/// "not supported", and callers treat it as "no window" — which is exactly what
/// the hosted UI does for an offscreen run.
#[derive(Default)]
pub struct Frame {
    info: IntegrationInfo,
}

impl std::fmt::Debug for Frame {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("Frame(novaos)")
    }
}

impl Frame {
    /// A frame with no window behind it (what the offscreen test harness uses).
    #[doc(hidden)]
    pub fn _new_kittest() -> Self {
        Self::default()
    }

    pub fn info(&self) -> &IntegrationInfo {
        &self.info
    }

    pub fn storage(&self) -> Option<&dyn Storage> {
        None
    }

    pub fn storage_mut(&mut self) -> Option<&mut (dyn Storage + 'static)> {
        None
    }
}

impl raw_window_handle::HasWindowHandle for Frame {
    fn window_handle(&self) -> Result<raw_window_handle::WindowHandle<'_>, raw_window_handle::HandleError> {
        Err(raw_window_handle::HandleError::NotSupported)
    }
}

impl raw_window_handle::HasDisplayHandle for Frame {
    fn display_handle(&self) -> Result<raw_window_handle::DisplayHandle<'_>, raw_window_handle::HandleError> {
        Err(raw_window_handle::HandleError::NotSupported)
    }
}

/// The application: one `logic` pass and one `ui` pass per frame.
pub trait App {
    /// Work before drawing: background jobs, opens, close checks. No painting.
    fn logic(&mut self, ctx: &egui::Context, frame: &mut Frame) {
        _ = (ctx, frame);
    }

    /// Draw the frame. The [`egui::Ui`] has no margin or background.
    fn ui(&mut self, ui: &mut egui::Ui, frame: &mut Frame);

    /// Called on shutdown and at intervals; the settings store flushes itself, so
    /// this is where an app hands over anything else it keeps.
    fn save(&mut self, _storage: &mut dyn Storage) {}

    /// Called once on shutdown, after [`Self::save`].
    fn on_exit(&mut self, _gl: Option<&glow::Context>) {}

    /// Filter or inject this frame's input before egui reads it.
    fn raw_input_hook(&mut self, _ctx: &egui::Context, _raw_input: &mut egui::RawInput) {}

    /// Background colour behind the app's panels.
    fn clear_color(&self, _visuals: &egui::Visuals) -> [f32; 4] {
        egui::Color32::from_rgba_unmultiplied(12, 12, 12, 180).to_normalized_gamma_f32()
    }

    /// Whether egui's own memory (window positions, …) is persisted.
    fn persist_egui_memory(&self) -> bool {
        true
    }

    /// Time between automatic [`Self::save`] calls.
    fn auto_save_interval(&self) -> core::time::Duration {
        core::time::Duration::from_secs(30)
    }
}

/// Options for the root window. Only [`Self::viewport`] is meaningful here; the
/// rest exist so an app's options builder compiles.
pub struct NativeOptions {
    pub viewport: egui::ViewportBuilder,
    pub multisampling: u16,
    pub depth_buffer: u8,
    pub stencil_buffer: u8,
    pub vsync: bool,
    pub persist_window: bool,
}

impl Default for NativeOptions {
    fn default() -> Self {
        Self {
            viewport: egui::ViewportBuilder::default(),
            multisampling: 0,
            depth_buffer: 0,
            stencil_buffer: 0,
            vsync: true,
            persist_window: true,
        }
    }
}

/// eframe's error type.
#[derive(Debug)]
pub enum Error {
    /// The app's creator failed.
    AppCreation(Box<dyn std::error::Error + Send + Sync>),
    /// This target has no window system to open.
    NoWindowSystem,
    /// Anything else.
    Other(String),
}

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Error::AppCreation(error) => write!(f, "the app could not be created: {error}"),
            Error::NoWindowSystem => f.write_str("eframe has no window system on NovaOS: NVP programs are composited by the window manager"),
            Error::Other(message) => f.write_str(message),
        }
    }
}

impl std::error::Error for Error {}

pub type Result<T = (), E = Error> = std::result::Result<T, E>;

/// Opens the root window and runs the app until it closes.
///
/// There is no window to open on NovaOS: `runner-nvp` installs the UI runtime on
/// its own `egui::Context` and drives [`App::logic`]/[`App::ui`] per frame.
pub fn run_native(
    _app_name: &str,
    _native_options: NativeOptions,
    _app_creator: Box<dyn FnOnce(&CreationContext<'_>) -> Result<Box<dyn App>, Box<dyn std::error::Error + Send + Sync>>>,
) -> Result {
    Err(Error::NoWindowSystem)
}

/// Where an app's own files live: `<program dir>/<app_id>` in the ESP.
pub fn storage_dir(app_id: &str) -> Option<PathBuf> {
    let dir = PathBuf::from("/NOVAOS").join(app_id);
    Some(dir)
}
