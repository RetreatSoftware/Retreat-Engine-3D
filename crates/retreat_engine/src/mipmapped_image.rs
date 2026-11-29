//! Textures with mipmaps: a file named `<name>.mip.png` loads as a PNG with a full mip chain made
//! on load (each level the 2x2 average of the one above), so large textures do not shimmer or turn
//! to noise in the distance. PNG cannot store mipmaps, Bevy makes none for PNG, and Bevy's GPU mip
//! generation needs compute shaders (not in WebGL2), so the engine makes them on the CPU, on the
//! asset loader's background tasks (in the browser: the one thread).
//!
//! The loader takes Bevy's own `ImageLoaderSettings` (sRGB or linear, sampler, where the image lives),
//! so a glTF file that names `wall.mip.png` gets the same settings it would give `wall.png`. A game's
//! art pipeline chooses the name (Dungeon-Crawler `scripts/medieval_town/convert.py`). Averaging is
//! done on the stored values (also for sRGB colors and normal maps): slightly darker or flatter in
//! the distance than an exact filter, invisible at the distances where small levels are used.

use bevy::asset::io::Reader;
use bevy::asset::{AssetLoader, LoadContext};
use bevy::image::{CompressedImageFormats, ImageLoaderSettings, ImageType};
use bevy::prelude::*;
use bevy::render::render_resource::TextureFormat;

/// The file ending that asks for mipmaps.
pub const MIPMAPPED_IMAGE_EXTENSION: &str = "mip.png";

/// Registers the `.mip.png` loader.
pub struct MipmappedImagePlugin;

impl Plugin for MipmappedImagePlugin {
    fn build(&self, app: &mut App) {
        app.register_asset_loader(MipmappedImageLoader);
    }
}

#[derive(Default, TypePath)]
struct MipmappedImageLoader;

impl AssetLoader for MipmappedImageLoader {
    type Asset = Image;
    type Settings = ImageLoaderSettings;
    type Error = std::io::Error;

    async fn load(
        &self,
        reader: &mut dyn Reader,
        settings: &ImageLoaderSettings,
        load_context: &mut LoadContext<'_>,
    ) -> Result<Image, Self::Error> {
        let mut bytes = Vec::new();
        reader.read_to_end(&mut bytes).await?;
        let path = load_context.path().to_string();
        let mut image = Image::from_buffer(
            &bytes,
            ImageType::Extension("png"),
            CompressedImageFormats::NONE,
            settings.is_srgb,
            settings.sampler.clone(),
            settings.asset_usage,
        )
        .map_err(|error| {
            std::io::Error::other(format!("`{path}` is not a readable PNG: {error}"))
        })?;
        let format = image.texture_descriptor.format;
        if !matches!(
            format,
            TextureFormat::Rgba8UnormSrgb | TextureFormat::Rgba8Unorm
        ) {
            return Err(std::io::Error::other(format!(
                "`{path}` decodes to {format:?}; .mip.png files must be 8-bit RGB or RGBA"
            )));
        }
        let size = image.texture_descriptor.size;
        let base = image.data.take().unwrap_or_default();
        let (levels, data) = rgba8_mip_chain(size.width, size.height, base);
        image.data = Some(data);
        image.texture_descriptor.mip_level_count = levels;
        Ok(image)
    }

    fn extensions(&self) -> &[&str] {
        &[MIPMAPPED_IMAGE_EXTENSION]
    }
}

/// How many mip levels a `width` x `height` image has, down to 1 x 1.
pub fn mip_level_count(width: u32, height: u32) -> u32 {
    32 - width.max(height).max(1).leading_zeros()
}

/// The whole mip chain of an RGBA8 image: the levels one after another, largest first (the layout
/// wgpu and Bevy expect for one layer). Each level halves each side (rounding down, at least 1); a
/// pixel is the average of the up to 2 x 2 pixels it covers. Pure, so it is tested directly.
pub fn rgba8_mip_chain(width: u32, height: u32, base: Vec<u8>) -> (u32, Vec<u8>) {
    let levels = mip_level_count(width, height);
    let mut chain = base;
    let (mut level_width, mut level_height) = (width as usize, height as usize);
    let mut level_start = 0;
    for _ in 1..levels {
        let next_width = (level_width / 2).max(1);
        let next_height = (level_height / 2).max(1);
        let mut next = Vec::with_capacity(next_width * next_height * 4);
        for y in 0..next_height {
            let rows = [
                (2 * y).min(level_height - 1),
                (2 * y + 1).min(level_height - 1),
            ];
            for x in 0..next_width {
                let columns = [
                    (2 * x).min(level_width - 1),
                    (2 * x + 1).min(level_width - 1),
                ];
                for channel in 0..4 {
                    let mut sum = 0u32;
                    for row in rows {
                        for column in columns {
                            sum += u32::from(
                                chain[level_start + (row * level_width + column) * 4 + channel],
                            );
                        }
                    }
                    next.push(((sum + 2) / 4) as u8);
                }
            }
        }
        level_start = chain.len();
        chain.extend_from_slice(&next);
        level_width = next_width;
        level_height = next_height;
    }
    (levels, chain)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn levels_go_down_to_one_pixel() {
        assert_eq!(mip_level_count(1, 1), 1);
        assert_eq!(mip_level_count(2048, 2048), 12);
        assert_eq!(mip_level_count(1024, 256), 11);
        assert_eq!(mip_level_count(3, 5), 3);
    }

    #[test]
    fn each_level_averages_the_one_above() {
        // 2 x 2: black, white, white, black -> one grey pixel.
        let base = vec![
            0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255,
        ];
        let (levels, chain) = rgba8_mip_chain(2, 2, base);
        assert_eq!(levels, 2);
        assert_eq!(chain.len(), 16 + 4);
        assert_eq!(&chain[16..], &[128, 128, 128, 255]);
    }

    #[test]
    fn the_chain_holds_every_level_of_a_wide_image() {
        let (levels, chain) = rgba8_mip_chain(8, 2, vec![10; 8 * 2 * 4]);
        assert_eq!(levels, 4);
        // 8x2, 4x1, 2x1, 1x1.
        assert_eq!(chain.len(), (16 + 4 + 2 + 1) * 4);
        assert!(chain.iter().all(|value| *value == 10));
    }
}
