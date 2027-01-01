//! The panel and authenticated display preview consume the same RGB565 frame.
#![forbid(unsafe_code)]
use crate::settings::Screen;
use alloc::{string::String, vec, vec::Vec};
use embedded_graphics::{
    pixelcolor::Rgb565,
    prelude::*,
    primitives::{PrimitiveStyle, Rectangle, RoundedRectangle, Triangle},
};
use m5stack_avatar_rs::{stackchan::StackchanAvatar, Expression};
use u8g2_fonts::{
    fonts,
    types::{FontColor, HorizontalAlignment, VerticalPosition},
    FontRenderer,
};

#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum Face {
    #[default]
    Neutral,
    Happy,
    Sad,
    Angry,
    Thinking,
    Sleepy,
    Surprise,
}
impl Face {
    pub fn parse(name: &str) -> Option<Self> {
        Some(match name {
            "happy" => Self::Happy,
            "sad" => Self::Sad,
            "angry" => Self::Angry,
            "thinking" | "doubt" => Self::Thinking,
            "sleepy" => Self::Sleepy,
            "neutral" => Self::Neutral,
            "surprise" => Self::Surprise,
            _ => return None,
        })
    }
    fn expression(self) -> Expression {
        match self {
            Self::Happy => Expression::Happy,
            Self::Sad => Expression::Sad,
            Self::Angry => Expression::Angry,
            Self::Thinking => Expression::Doubt,
            Self::Sleepy => Expression::Sleepy,
            _ => Expression::Neutral,
        }
    }
}

#[derive(Clone)]
pub struct View {
    pub face: Face,
    pub caption: String,
    pub style: Screen,
    pub since: u32,
    pub mouth: u8,
    pub gaze: f32,
    pub nods: u8,
    pub menu: Option<Panel>,
}

#[derive(Clone, Default)]
pub struct Panel {
    pub tab: usize,
    pub rows: [String; 5],
}

pub struct Frame(pub Vec<u8>);
impl Frame {
    pub fn blank() -> Self {
        Self(vec![0; 320 * 240 * 2])
    }
    fn put(&mut self, x: i32, y: i32, color: Rgb565) {
        if (0..320).contains(&x) && (0..240).contains(&y) {
            let at = (y as usize * 320 + x as usize) * 2;
            self.0[at..at + 2].copy_from_slice(&color.into_storage().to_be_bytes());
        }
    }
    fn rect(&mut self, x: i32, y: i32, w: u32, h: u32, c: Rgb565) {
        let _ = Rectangle::new(Point::new(x, y), Size::new(w, h))
            .into_styled(PrimitiveStyle::with_fill(c))
            .draw(self);
    }
}
impl OriginDimensions for Frame {
    fn size(&self) -> Size {
        Size::new(320, 240)
    }
}
impl DrawTarget for Frame {
    type Color = Rgb565;
    type Error = core::convert::Infallible;
    fn draw_iter<I: IntoIterator<Item = Pixel<Rgb565>>>(
        &mut self,
        pixels: I,
    ) -> Result<(), Self::Error> {
        for Pixel(p, c) in pixels {
            self.put(p.x, p.y, c)
        }
        Ok(())
    }
    fn clear(&mut self, color: Rgb565) -> Result<(), Self::Error> {
        let [a, b] = color.into_storage().to_be_bytes();
        if a == b {
            self.0.fill(a)
        } else {
            for dst in self.0.as_chunks_mut::<2>().0 {
                dst.copy_from_slice(&[a, b])
            }
        }
        Ok(())
    }
}

// Render a native 12/16-pixel Japanese glyph, then scale to the requested size.
// Clip glyphs at the bubble edges even while a long reply scrolls across them.
struct TextArea<'a> {
    target: &'a mut Frame,
    x: i32,
    y: i32,
    left: i32,
    right: i32,
    scale: i32,
}
impl OriginDimensions for TextArea<'_> {
    fn size(&self) -> Size {
        Size::new(320, 240)
    }
}
impl DrawTarget for TextArea<'_> {
    type Color = Rgb565;
    type Error = core::convert::Infallible;
    fn draw_iter<I: IntoIterator<Item = Pixel<Rgb565>>>(
        &mut self,
        pixels: I,
    ) -> Result<(), Self::Error> {
        for Pixel(p, c) in pixels {
            let x = p.x * self.scale;
            let y = p.y * self.scale;
            for dx in x.div_euclid(4)..(x + self.scale).div_euclid(4) {
                if !(self.left..self.right).contains(&(self.x + dx)) {
                    continue;
                }
                for dy in y.div_euclid(4)..(y + self.scale).div_euclid(4) {
                    self.target.put(self.x + dx, self.y + dy, c)
                }
            }
        }
        Ok(())
    }
}

fn font(size: u16) -> (FontRenderer, i32) {
    if size == 12 || size == 24 {
        (
            FontRenderer::new::<fonts::u8g2_font_b12_t_japanese3>().with_ignore_unknown_chars(true),
            i32::from(size) / 3,
        )
    } else {
        (
            FontRenderer::new::<fonts::u8g2_font_b16_t_japanese3>().with_ignore_unknown_chars(true),
            i32::from(size) / 4,
        )
    }
}
fn width(text: &str, size: u16) -> i32 {
    let (f, s) = font(size);
    f.get_rendered_dimensions(text, Point::zero(), VerticalPosition::Baseline)
        .map(|dim| dim.advance.x * s / 4)
        .unwrap_or(0)
}
fn text(
    frame: &mut Frame,
    label: &str,
    size: u16,
    xy: (i32, i32),
    clip: (i32, i32),
    color: Rgb565,
) {
    let (font, scale) = font(size);
    let mut target = TextArea {
        target: frame,
        x: xy.0,
        y: xy.1,
        left: clip.0,
        right: clip.1,
        scale,
    };
    let _ = font.render_aligned(
        label,
        Point::zero(),
        VerticalPosition::Center,
        HorizontalAlignment::Left,
        FontColor::Transparent(color),
        &mut target,
    );
}
fn panel(frame: &mut Frame, menu: &Panel, elapsed: u32) {
    let _ = frame.clear(Rgb565::BLACK);
    let accent = Rgb565::new(7, 55, 24);
    for (i, s) in ["会話", "マイク", "画面", "情報", "記憶"]
        .iter()
        .enumerate()
    {
        let x = 64 * i as i32;
        let selected = menu.tab == i;
        if selected {
            frame.rect(x, 0, 64, 30, accent)
        }
        text(
            frame,
            s,
            16,
            (x + 32 - width(s, 16) / 2, 15),
            (x, x + 64),
            if selected {
                Rgb565::BLACK
            } else {
                Rgb565::WHITE
            },
        );
    }
    for (i, label) in menu.rows.iter().enumerate() {
        let y = 30 + 40 * i as i32;
        frame.rect(0, y, 320, 1, Rgb565::new(5, 12, 6));
        let w = width(label, 16);
        let x = 8 - scroll(w, 304, 38, elapsed);
        text(
            frame,
            label,
            16,
            (x, y + 20),
            (8, 312),
            if i == 4 { accent } else { Rgb565::WHITE },
        );
    }
}
fn scroll(w: i32, inner: i32, speed: u16, age: u32) -> i32 {
    if w <= inner {
        return 0;
    }
    let run = (w - inner) as u64;
    let v = u64::from(speed);
    let t = (u64::from(age) * v / 1000) % (run + 2 * v);
    t.saturating_sub(v).min(run) as i32
}
fn balloon(frame: &mut Frame, v: &View, now: u32) {
    let s = v.style;
    let w = width(&v.caption, s.font);
    let outer = (w + 24).clamp(50, i32::from(s.width));
    let inner = outer - 24;
    let left = 160 - outer / 2;
    let h = u32::from(s.font) + 16;
    let top = 230 - h as i32;
    let style = PrimitiveStyle::with_fill(Rgb565::WHITE);
    let _ = RoundedRectangle::with_equal_corners(
        Rectangle::new(Point::new(left, top), Size::new(outer as u32, h)),
        Size::new(12, 12),
    )
    .into_styled(style)
    .draw(frame);
    let _ = Triangle::new(
        Point::new(155, top - 6),
        Point::new(161, top + 2),
        Point::new(172, top + 2),
    )
    .into_styled(style)
    .draw(frame);
    let x = left + 12 - scroll(w, inner, s.speed, crate::elapsed(now, v.since));
    text(
        frame,
        &v.caption,
        s.font,
        (x, top + h as i32 / 2),
        (left + 12, left + 12 + inner),
        Rgb565::BLACK,
    )
}
pub struct Renderer {
    avatar: StackchanAvatar<Rgb565>,
    pub frame: Frame,
}
impl Default for Renderer {
    fn default() -> Self {
        Self {
            avatar: StackchanAvatar::new(),
            frame: Frame::blank(),
        }
    }
}
impl Renderer {
    pub fn render(&mut self, now: u32, v: &View) {
        if let Some(menu) = &v.menu {
            panel(&mut self.frame, menu, crate::elapsed(now, v.since));
            return;
        }
        self.avatar.set_expression(v.face.expression());
        self.avatar.set_mouth_open(if v.face == Face::Surprise {
            0.84
        } else {
            (v.mouth.min(100) as f32) / 100.
        });
        self.avatar
            .set_gaze(v.gaze, if v.face == Face::Thinking { -0.4 } else { 0. });
        self.avatar.request_full_repaint();
        let age = crate::elapsed(now, v.since);
        let dy = if v.face == Face::Happy && age < 220 * u32::from(v.nods) {
            if age % 220 < 110 {
                6
            } else {
                -2
            }
        } else {
            0
        };
        let _ = self
            .avatar
            .tick(now, &mut self.frame.translated(Point::new(0, dy)));
        if !v.caption.is_empty() {
            balloon(&mut self.frame, v, now)
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn draw_and_scroll_japanese_at_every_size() {
        let mut r = Renderer::default();
        let mut view = View {
            face: Face::Happy,
            caption: "スタックちゃん、おはよう。きょうもいい天気だね。".into(),
            style: Screen::default(),
            since: 0,
            mouth: 0,
            gaze: 0.,
            nods: 0,
            menu: None,
        };
        for size in [12, 16, 20, 24] {
            view.style.font = size;
            assert!(width(&view.caption, size) > 160);
            r.render(0, &view);
            assert_eq!(r.frame.0.len(), 153600);
            let strip = r.frame.0[200 * 640..].to_vec();
            r.render(3000, &view);
            assert_ne!(r.frame.0[200 * 640..], strip);
        }
        view.menu = Some(Panel::default());
        r.render(3300, &view);
        assert!(r.frame.0[..30 * 640].iter().any(|c| *c != 0));
    }
}
