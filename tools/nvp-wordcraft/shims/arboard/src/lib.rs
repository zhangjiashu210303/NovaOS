//! `arboard` for bare-metal NovaOS.
//!
//! Upstream `arboard` reaches the OS clipboard through X11/Wayland, Win32 or
//! AppKit.  None of those exist inside an NVP program, and its Linux backend
//! (x11rb + wl-clipboard-rs) does not even compile for hermit.  Applications
//! that genuinely need a clipboard on NovaOS get one from the host
//! (`craft_platform::Clipboard`), so this crate only has to satisfy the
//! *type* surface: everything here is an in-process buffer that starts empty.
//!
//! Behaviour: `set_*` stores the value, `get_*` returns it, `clear` empties it.
//! There is no cross-process exchange, which matches what a single-address-space
//! unikernel can offer anyway.

use std::borrow::Cow;
use std::path::{Path, PathBuf};

/// An error that might happen during a clipboard operation.
#[non_exhaustive]
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Error {
    /// The clipboard contents were not available in the requested format.
    ContentNotAvailable,
    /// The selected clipboard is not supported by this configuration.
    ClipboardNotSupported,
    /// The native clipboard is not accessible due to being held by another party.
    ClipboardOccupied,
    /// The data could not be converted to the appropriate format.
    ConversionFailure,
    /// Anything else.
    Unknown { description: String },
}

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Error::ContentNotAvailable => f.write_str("The clipboard contents were not available in the requested format or the clipboard is empty."),
            Error::ClipboardNotSupported => f.write_str("The selected clipboard is not supported with the current system configuration."),
            Error::ClipboardOccupied => f.write_str("The native clipboard is not accessible due to being held by another party."),
            Error::ConversionFailure => f.write_str("The image or the text that was about to be transferred to/from the clipboard could not be converted to the appropriate format."),
            Error::Unknown { description } => write!(f, "Unknown error while interacting with the clipboard: {description}"),
        }
    }
}

impl std::error::Error for Error {}

/// RGBA8 pixels, row-major, `bytes.len() == width * height * 4`.
#[cfg(feature = "image-data")]
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ImageData<'a> {
    pub width: usize,
    pub height: usize,
    pub bytes: Cow<'a, [u8]>,
}

#[cfg(feature = "image-data")]
impl ImageData<'_> {
    pub fn into_owned_bytes(self) -> Cow<'static, [u8]> {
        self.bytes.into_owned().into()
    }

    pub fn to_owned_img(&self) -> ImageData<'static> {
        ImageData { width: self.width, height: self.height, bytes: self.bytes.clone().into_owned().into() }
    }
}

#[derive(Default)]
struct Contents {
    text: Option<String>,
    html: Option<String>,
    image: Option<(usize, usize, Vec<u8>)>,
    files: Vec<PathBuf>,
}

/// The OS independent clipboard handle.
#[derive(Default)]
pub struct Clipboard {
    contents: Contents,
}

impl std::fmt::Debug for Clipboard {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("Clipboard(novaos)")
    }
}

impl Clipboard {
    /// Always succeeds: the buffer lives in this process.
    pub fn new() -> Result<Self, Error> {
        Ok(Self::default())
    }

    pub fn get_text(&mut self) -> Result<String, Error> {
        self.contents.text.clone().ok_or(Error::ContentNotAvailable)
    }

    pub fn set_text<'a, T: Into<Cow<'a, str>>>(&mut self, text: T) -> Result<(), Error> {
        self.contents.text = Some(text.into().into_owned());
        Ok(())
    }

    pub fn set_html<'a, T: Into<Cow<'a, str>>>(
        &mut self,
        html: T,
        alt: Option<Cow<'a, str>>,
    ) -> Result<(), Error> {
        let html = html.into().into_owned();
        if self.contents.text.is_none() {
            self.contents.text = alt.map(|a| a.into_owned());
        }
        self.contents.html = Some(html);
        Ok(())
    }

    #[cfg(feature = "image-data")]
    pub fn get_image(&mut self) -> Result<ImageData<'static>, Error> {
        let (width, height, bytes) = self.contents.image.clone().ok_or(Error::ContentNotAvailable)?;
        Ok(ImageData { width, height, bytes: Cow::Owned(bytes) })
    }

    #[cfg(feature = "image-data")]
    pub fn set_image(&mut self, image: ImageData) -> Result<(), Error> {
        self.contents.image = Some((image.width, image.height, image.bytes.into_owned()));
        Ok(())
    }

    #[cfg(not(feature = "image-data"))]
    pub fn set_image(&mut self, _image: ()) -> Result<(), Error> {
        Err(Error::ClipboardNotSupported)
    }

    pub fn clear(&mut self) -> Result<(), Error> {
        self.contents = Contents::default();
        Ok(())
    }

    pub fn clear_with(&mut self) -> Clear<'_> {
        Clear { cb: self }
    }

    pub fn get(&mut self) -> Get<'_> {
        Get { cb: self }
    }

    pub fn set(&mut self) -> Set<'_> {
        Set { cb: self }
    }
}

/// Builder returned by [`Clipboard::clear_with`].
pub struct Clear<'clipboard> {
    cb: &'clipboard mut Clipboard,
}

impl Clear<'_> {
    pub fn default(self) -> Result<(), Error> {
        self.cb.clear()
    }
}

/// Builder returned by [`Clipboard::get`].
pub struct Get<'clipboard> {
    cb: &'clipboard mut Clipboard,
}

impl Get<'_> {
    pub fn text(self) -> Result<String, Error> {
        self.cb.get_text()
    }

    #[cfg(feature = "image-data")]
    pub fn image(self) -> Result<ImageData<'static>, Error> {
        self.cb.get_image()
    }

    pub fn html(self) -> Result<String, Error> {
        self.cb.contents.html.clone().ok_or(Error::ContentNotAvailable)
    }

    pub fn file_list(self) -> Result<Vec<PathBuf>, Error> {
        if self.cb.contents.files.is_empty() {
            return Err(Error::ContentNotAvailable);
        }
        Ok(self.cb.contents.files.clone())
    }
}

/// Builder returned by [`Clipboard::set`].
pub struct Set<'clipboard> {
    cb: &'clipboard mut Clipboard,
}

impl Set<'_> {
    pub fn text<'a, T: Into<Cow<'a, str>>>(self, text: T) -> Result<(), Error> {
        self.cb.set_text(text)
    }

    pub fn html<'a, T: Into<Cow<'a, str>>>(self, html: T, alt: Option<Cow<'a, str>>) -> Result<(), Error> {
        self.cb.set_html(html, alt)
    }

    #[cfg(feature = "image-data")]
    pub fn image(self, image: ImageData) -> Result<(), Error> {
        self.cb.set_image(image)
    }

    pub fn file_list(self, file_list: &[impl AsRef<Path>]) -> Result<(), Error> {
        self.cb.contents.files = file_list.iter().map(|p| p.as_ref().to_path_buf()).collect();
        Ok(())
    }

    pub fn default(self) -> Result<(), Error> {
        self.cb.clear()
    }
}
