//! 미리보기 세션 = 렌더(창 처리기)와 같은 결과인지, 진짜 샘플 영상으로(없으면 건너뜀).
//! 실행: cargo test --release --test preview -- --nocapture
use std::time::Instant;

use vn::engine::{self, Image, Pixels, Preview, PreviewSetup, Renderer, RendererSetup, Settings};
use vn::source::Source;

const SAMPLE: &str = "../sample/video/noise_video.mov";
const START: usize = 30;
const COUNT: usize = 31;
const T: usize = 45;
const DOWN: usize = 2;

struct Ctx {
    src: Source,
    g: Vec<f64>,
    cells: Vec<f64>,
    cells_c: usize,
    sky: Vec<f32>,
}

fn frames(c: &Ctx, half: usize) -> Vec<(i32, Image)> {
    let lo = T - half;
    let ims = c.src.images(lo, 2 * half + 1, &|_| true).unwrap();
    ims.into_iter().enumerate().map(|(i, im)| ((lo + i) as i32, im.unwrap())).collect()
}

/// 렌더 결과 SDR 미리보기(장 전체)
fn rendered(c: &Ctx, s: &Settings) -> Vec<u8> {
    rendered_with(c, s, None)
}

/// steady = 제자리 물체(원래 크기 0/1)를 넣은 처리기
fn rendered_with(c: &Ctx, s: &Settings, steady: Option<&[u8]>) -> Vec<u8> {
    let info = c.src.info();
    let mut r = Renderer::new(&RendererSetup {
        settings: s,
        transfer: &info.transfer,
        matrix: &info.matrix,
        start: START as i32,
        g: &c.g,
        cells: Some((&c.cells, c.cells_c)),
        sky: Some((&c.sky, info.height, info.width)),
        sky_key: None,
        strip_rows: -1,
        hold_aligned: false,
        gpu_lean: false,
        compact: None,
    })
    .unwrap();
    if let Some(m) = steady {
        r.steady(m, info.height, info.width).unwrap();
    }
    for (k, im) in frames(c, s.reach() as usize) {
        r.add(k, im).unwrap();
    }
    let (lo, hi) = (START as i32, (START + COUNT) as i32);
    let o = r.submit(T as i32, lo, hi, None).unwrap().or_else(|| r.flush().unwrap()).unwrap();
    o.sdr(&info.matrix, DOWN).unwrap()
}

fn crop(full: &[u8], fw: usize, (x, y, w, h): (usize, usize, usize, usize)) -> Vec<u8> {
    (y..y + h).flat_map(|r| full[(r * fw + x) * 3..(r * fw + x + w) * 3].iter().copied()).collect()
}

fn max_diff(a: &[u8], b: &[u8]) -> (u8, usize) {
    assert_eq!(a.len(), b.len());
    let d: Vec<u8> = a.iter().zip(b).map(|(x, y)| x.abs_diff(*y)).collect();
    (*d.iter().max().unwrap(), d.iter().filter(|&&v| v > 0).count())
}

fn sdr(p: Pixels) -> Vec<u8> {
    match p {
        Pixels::Sdr(v) => v,
        Pixels::Linear(_) => panic!("SDR 을 달라고 했음"),
    }
}

/// 시험 영상 → (분석, 앞뒤 7장 넣은 미리보기 세션). 샘플이 없으면 None(건너뜀)
fn open() -> Option<(Ctx, Preview)> {
    if !std::path::Path::new(SAMPLE).is_file() {
        eprintln!("샘플 없음 → 건너뜀");
        return None;
    }
    engine::set_threads(vn::render::cpu_count());
    let src = Source::open(SAMPLE).unwrap();
    let info = src.info().clone();
    let base = Settings::from_json(&serde_json::json!({})).unwrap();
    let (lumas, t, sh, sw) = src.small_lumas(START, COUNT, &|_| Ok(())).unwrap();
    let (g, cells) = engine::flicker_analysis(&lumas, t, sh, sw, &base).unwrap();
    let (gy, gx) = engine::flicker_grid(sh, sw, &base).unwrap();
    let mid = T - 7;
    let sky_in = src.images(mid - 7, 15, &|j| [0, 6, 7, 8, 14].contains(&j)).unwrap();
    let sky = engine::find_sky(&sky_in, 7, info.height, info.width).unwrap();
    drop(sky_in);
    let c = Ctx { src, g, cells, cells_c: gy * gx, sky };

    let mut pv = Preview::new(&PreviewSetup {
        transfer: &info.transfer,
        matrix: &info.matrix,
        start: START as i32,
        g: &c.g,
        cells: Some((&c.cells, c.cells_c)),
        sky: Some((&c.sky, info.height, info.width)),
        sky_key: None,
        sky_drift: (0.0, 0.0),
    })
    .unwrap();
    for (k, im) in frames(&c, 7) {
        pv.add(k, im).unwrap();
    }
    Some((c, pv))
}

#[test]
fn preview_matches_render() {
    let Some((c, mut pv)) = open() else { return };
    let info = c.src.info().clone();
    let base = Settings::from_json(&serde_json::json!({})).unwrap(); // 기본: 하늘 맞추기·섬세하게 5장·다듬기
    let (lo, hi) = (START as i32, (START + COUNT) as i32);
    let (fw, fh) = (info.width / DOWN, info.height / DOWN);
    let full = (0, 0, info.width as i32, info.height as i32);

    // 1) 장 전체 = 렌더와 같은 값
    let t0 = Instant::now();
    let (p, oh, ow) = pv.region(Some(&base), T as i32, lo, hi, full, DOWN as i32, false).unwrap();
    println!("처음(겹치기부터) 장 전체: {:.2}초", t0.elapsed().as_secs_f64());
    assert_eq!((oh, ow), (fh, fw));
    let (d, n) = max_diff(&sdr(p), &rendered(&c, &base));
    println!("장 전체 vs 렌더: 최대 차 {d}, 다른 점 {n}");
    assert_eq!(d, 0);

    // 2) 다듬기 손잡이만 바꿈 → 영역만 다시 다듬기(빠름), 렌더 같은 자리와 비교
    let knob = Settings::from_json(&serde_json::json!({"luma_amount": 0.5, "sharpen": 0.3})).unwrap();
    let rect = (1024, 512, 1024, 576);
    let t0 = Instant::now();
    let (p, _, _) = pv.region(Some(&knob), T as i32, lo, hi, rect, DOWN as i32, false).unwrap();
    println!("다듬기 손잡이만 바꿈, 영역 1024×576: {:.2}초", t0.elapsed().as_secs_f64());
    let want = crop(&rendered(&c, &knob), fw, (512, 256, 512, 288));
    let (d, n) = max_diff(&sdr(p), &want);
    println!("영역 다듬기 vs 렌더 같은 자리: 최대 차 {d}, 다른 점 {n} / {}", want.len());
    assert!(d <= 1, "영역 다듬기가 렌더와 다름: {d}");

    // 3) 겹치기 손잡이 바꿈 → 다시 겹치기(A·B 두 벌 기억: base 는 아직 있음)
    let wide = Settings::from_json(&serde_json::json!({"window": 9})).unwrap();
    let t0 = Instant::now();
    pv.region(Some(&wide), T as i32, lo, hi, rect, DOWN as i32, false).unwrap();
    println!("겹칠 장 수 9 로: {:.2}초", t0.elapsed().as_secs_f64());
    let t0 = Instant::now();
    pv.region(Some(&base), T as i32, lo, hi, rect, DOWN as i32, false).unwrap();
    println!("A 로 돌아감(기억): {:.2}초", t0.elapsed().as_secs_f64());

    // 3b) 섞기 손잡이만 바꿈(강하게·세기) → 이웃 맞추기는 기억한 것 그대로, 렌더(처음부터)와 같은 값
    for js in [serde_json::json!({"stack": "reject"}), serde_json::json!({"strength": 1.5})] {
        let st = Settings::from_json(&js).unwrap();
        let t0 = Instant::now();
        let (p, _, _) = pv.region(Some(&st), T as i32, lo, hi, full, DOWN as i32, false).unwrap();
        println!("섞기 손잡이 {js}: {:.2}초", t0.elapsed().as_secs_f64());
        let (d, n) = max_diff(&sdr(p), &rendered(&c, &st));
        println!("{js} vs 렌더: 최대 차 {d}, 다른 점 {n}");
        assert_eq!(d, 0);
    }

    // 4) 원본 영역 = 원본 미리보기 같은 자리, HDR 선형 그림은 크기·범위만
    let (p, _, _) = pv.region(None, T as i32, lo, hi, rect, DOWN as i32, false).unwrap();
    let orig = frames(&c, 0).pop().unwrap().1.preview(&info.matrix, DOWN).unwrap();
    assert_eq!(max_diff(&sdr(p), &crop(&orig, fw, (512, 256, 512, 288))).0, 0);
    let (p, oh, ow) = pv.region(Some(&base), T as i32, lo, hi, rect, DOWN as i32, true).unwrap();
    let Pixels::Linear(v) = p else { panic!() };
    assert_eq!(v.len(), oh * ow * 3);
    let peak = v.iter().cloned().fold(0f32, f32::max);
    println!("선형 그림 최대 = 보통 흰색의 {peak:.2}배");
    assert!(v.iter().all(|x| x.is_finite() && *x >= 0.0));

    // 5) 별 밝게(장 전체 통계) → 장 전체 다듬기 후 자름 = 렌더 같은 자리
    let boost = Settings::from_json(&serde_json::json!({"star_boost": 1.5})).unwrap();
    let t0 = Instant::now();
    let (p, _, _) = pv.region(Some(&boost), T as i32, lo, hi, rect, DOWN as i32, false).unwrap();
    println!("별 밝게 1.5(장 전체 다듬기): {:.2}초", t0.elapsed().as_secs_f64());
    let (d, _) = max_diff(&sdr(p), &crop(&rendered(&c, &boost), fw, (512, 256, 512, 288)));
    println!("별 밝게 vs 렌더: 최대 차 {d}");
    assert_eq!(d, 0);

    // 6) 노이즈 손으로 재기: 하늘 네모 → 기록. 자동 기록을 그대로 고정하면 결과 같음, JSON 왕복 같음
    let boxes = [(1600, 200, 256, 256), (2600, 300, 256, 256)];
    let t0 = Instant::now();
    let (auto, by_box) = pv.profiles(&base, T as i32, lo, hi, &boxes).unwrap();
    println!("노이즈 기록(자동 + 네모 2개): {:.2}초", t0.elapsed().as_secs_f64());
    let by_box = by_box.unwrap();
    let (nb, bins) = engine::profile_size();
    let per = bins + 1 + nb * bins;
    for c in 0..3 {
        let r: Vec<String> = (0..nb)
            .map(|b| {
                let i = c * per + bins + 1 + b * bins + bins / 2;
                format!("{:.2}", by_box[i] / auto[i])
            })
            .collect();
        println!("  채널 {c} 대역별 네모/자동 비율(채널마다 한 값): {}", r.join(" "));
        assert!(r.windows(2).all(|w| w[0] == w[1]), "채널 안 대역은 같은 비율");
    }
    let back = engine::profiles_from_json(&engine::profiles_to_json(&by_box, serde_json::json!({}))).unwrap();
    assert_eq!(back, by_box);
    let (plain, _, _) = pv.region(Some(&base), T as i32, lo, hi, rect, DOWN as i32, false).unwrap();
    pv.fix_profiles(Some(&auto)).unwrap();
    let (fixed, _, _) = pv.region(Some(&base), T as i32, lo, hi, rect, DOWN as i32, false).unwrap();
    assert_eq!(max_diff(&sdr(plain.clone_sdr()), &sdr(fixed)).0, 0, "자동 기록을 고정 = 같은 결과");
    let double: Vec<f64> = auto.iter().enumerate().map(|(i, v)| if i % per > bins { v * 2.0 } else { *v }).collect();
    pv.fix_profiles(Some(&double)).unwrap();
    let (strong, _, _) = pv.region(Some(&base), T as i32, lo, hi, rect, DOWN as i32, false).unwrap();
    let (d, n) = max_diff(&sdr(plain), &sdr(strong));
    println!("노이즈 기록 2배로 고정: 바뀐 점 {n}, 최대 차 {d}");
    assert!(n > 0);
    pv.fix_profiles(None).unwrap();
}

/// 제자리 물체: 하늘 안 작은 네모들(가짜 전깃줄 자리) → 미리보기 = 렌더(섬세하게·평균 = 둘레 경계 고르기까지)
#[test]
fn preview_steady_matches_render() {
    let Some((c, mut pv)) = open() else { return };
    let info = c.src.info().clone();
    let (lo, hi) = (START as i32, (START + COUNT) as i32);
    let full = (0, 0, info.width as i32, info.height as i32);
    let steady = fake_steady(&c.sky, info.height, info.width);
    pv.steady(Some((&steady, info.height, info.width))).unwrap();
    for js in [serde_json::json!({}), serde_json::json!({"stack": "mean"})] {
        let st = Settings::from_json(&js).unwrap();
        let (p, _, _) = pv.region(Some(&st), T as i32, lo, hi, full, DOWN as i32, false).unwrap();
        let got = sdr(p);
        let (d, n) = max_diff(&got, &rendered_with(&c, &st, Some(&steady)));
        println!("제자리 물체 {js} vs 렌더: 최대 차 {d}, 다른 점 {n}");
        assert_eq!(d, 0);
        assert_ne!(got, rendered(&c, &st), "제자리 물체가 결과를 바꿈");
    }
}

/// 하늘(지도 ≥ 0.9) 안 300화소 간격 12×12 네모
fn fake_steady(sky: &[f32], h: usize, w: usize) -> Vec<u8> {
    let mut m = vec![0u8; h * w];
    for cy in (150..h.saturating_sub(12)).step_by(300) {
        for cx in (150..w.saturating_sub(12)).step_by(300) {
            if sky[cy * w + cx] < 0.9 {
                continue;
            }
            for y in cy..cy + 12 {
                m[y * w + cx..y * w + cx + 12].fill(1);
            }
        }
    }
    assert!(m.contains(&1), "시험 영상에 하늘이 있어야 함");
    m
}

trait CloneSdr {
    fn clone_sdr(&self) -> Pixels;
}
impl CloneSdr for Pixels {
    fn clone_sdr(&self) -> Pixels {
        match self {
            Pixels::Sdr(v) => Pixels::Sdr(v.clone()),
            Pixels::Linear(v) => Pixels::Linear(v.clone()),
        }
    }
}
