//! 깜빡임 곱: 전체를 훑기 전엔 보는 장 근처만(묶음마다), 훑은 뒤엔 전체로. A·B 깜빡임 손잡이가 다르면 각자 것
use std::collections::{BTreeMap, BTreeSet};

use vn::engine::{self, Result, Settings};
use vn::source::Source;

use super::scan::Scan;

// 전체를 훑기 전: 깜빡임 곱을 BLOCK 장 묶음마다 그 앞뒤 PAD 장까지의 작은 밝기로 재고, 한 번 잰 묶음은 바꾸지 않음
// (미리보기가 기억해 둔 결과는 설정·장으로만 찾음 → 값이 바뀌면 어긋남). PAD = 깜빡임 다듬기 창 15장의 반 + 1
const BLOCK: usize = 8;
const PAD: usize = 8;
// 이 설정이 바뀌면 깜빡임 곱을 다시 잼
const FLICKER_KEYS: [&str; 6] = ["flicker", "flicker_local", "flicker_window", "real_change", "flicker_cells", "flicker_limit"];

/// 전체를 훑기 전: 보는 장 근처만 작게 훑어 둔 밝기(장 번호 → 작은 밝기)
#[derive(Default)]
pub(super) struct Near {
    pub(super) lumas: BTreeMap<usize, Vec<f32>>,
    pub(super) dims: (usize, usize), // (높이, 폭) — 처음 훑을 때 정해짐
}

impl Near {
    /// [lo, hi) 중 아직 안 훑은 장을 훑음(이어진 것끼리 한 번에). progress(다 읽은 장, 읽을 장) 가 Err 면 그만둠
    pub(super) fn ensure(
        &mut self,
        src: &Source,
        lo: usize,
        hi: usize,
        progress: &(dyn Fn(usize, usize) -> Result<()> + Sync),
    ) -> Result<()> {
        let todo = (lo..hi).filter(|j| !self.lumas.contains_key(j)).count();
        let mut before = 0;
        let mut k = lo;
        while k < hi {
            if self.lumas.contains_key(&k) {
                k += 1;
                continue;
            }
            let end = (k..hi).find(|j| self.lumas.contains_key(j)).unwrap_or(hi);
            let (l, t, sh, sw) = src.small_lumas(k, end - k, &|d| progress(before + d, todo))?;
            if t < end - k {
                return Err(vn::t!("{}~{}번 장을 다 못 읽었습니다", "Couldn't read all of frames {}-{}", k + 1, end));
            }
            self.dims = (sh, sw);
            for (j, v) in l.chunks_exact(sh * sw).enumerate() {
                self.lumas.insert(k + j, v.to_vec());
            }
            before += end - k;
            k = end;
        }
        Ok(())
    }
}

/// 묶음 b 를 잴 때 쓰는 장 [a, z): 묶음 + 앞뒤 PAD 장(원본 안으로)
fn block_span(b: usize, n: usize) -> (usize, usize) {
    ((b * BLOCK).saturating_sub(PAD), ((b + 1) * BLOCK + PAD).min(n))
}

/// [lo, hi] 장이 든 묶음들을 재는 데 필요한 장 [a, z)
pub(super) fn near_span(lo: usize, hi: usize, n: usize) -> (usize, usize) {
    (block_span(lo / BLOCK, n).0, block_span(hi / BLOCK, n).1)
}

/// 깜빡임 손잡이 한 벌로 잰 깜빡임 곱
pub(super) struct Flicker {
    pub(super) sig: String,
    pub(super) g: Vec<f64>,
    pub(super) cells: Vec<f64>,
    pub(super) grid: (usize, usize),
    blocks: Option<BTreeSet<usize>>, // 전체를 훑기 전: 잰 묶음(안 잰 장은 곱 1). None = 전체로 잰 것
    ver: usize,                      // 묶음을 더 잴 때마다 늘림 → 미리보기에 다시 넣음
}

impl Flicker {
    pub(super) fn measure(scan: &Scan, s: &Settings) -> Result<Flicker> {
        let (g, cells) = engine::flicker_analysis(&scan.lumas, scan.t, scan.sh, scan.sw, s)?;
        Ok(Flicker { sig: flicker_sig(s), g, cells, grid: engine::flicker_grid(scan.sh, scan.sw, s)?, blocks: None, ver: 0 })
    }

    /// 전체를 훑기 전: 아직 잰 묶음 없음
    pub(super) fn empty(n: usize, (sh, sw): (usize, usize), s: &Settings) -> Result<Flicker> {
        let grid = engine::flicker_grid(sh, sw, s)?;
        Ok(Flicker {
            sig: flicker_sig(s),
            g: vec![1.0; n],
            cells: vec![1.0; n * grid.0 * grid.1],
            grid,
            blocks: Some(BTreeSet::new()),
            ver: 0,
        })
    }

    /// 전체를 훑기 전: [lo, hi] 장이 든 묶음 중 안 잰 것을 잼(near 에 near_span 장이 들어 있어야 함)
    pub(super) fn fill(&mut self, near: &Near, s: &Settings, lo: usize, hi: usize) -> Result<()> {
        let Some(done) = self.blocks.as_mut() else { return Ok(()) };
        let (n, c, (sh, sw)) = (self.g.len(), self.grid.0 * self.grid.1, near.dims);
        let todo: Vec<usize> = (lo / BLOCK..=hi / BLOCK).filter(|b| !done.contains(b)).collect();
        for b in todo {
            let (a, z) = block_span(b, n);
            let mut l = Vec::with_capacity((z - a) * sh * sw);
            for k in a..z {
                l.extend_from_slice(near.lumas.get(&k).ok_or(vn::lang::tr("훑어 둔 밝기가 없습니다", "No scanned brightness"))?);
            }
            let (g, cells) = engine::flicker_analysis(&l, z - a, sh, sw, s)?;
            let (b0, b1) = (b * BLOCK, ((b + 1) * BLOCK).min(n));
            self.g[b0..b1].copy_from_slice(&g[b0 - a..b1 - a]);
            self.cells[b0 * c..b1 * c].copy_from_slice(&cells[(b0 - a) * c..(b1 - a) * c]);
            done.insert(b);
            self.ver += 1;
        }
        Ok(())
    }

    /// 장마다 칸 수
    pub(super) fn cells_n(&self) -> usize {
        self.grid.0 * self.grid.1
    }

    /// 미리보기에 넣어 둔 것과 같은지 보는 열쇠
    pub(super) fn key(&self) -> String {
        format!("{}#{}", self.sig, self.ver)
    }
}

pub(super) fn flicker_sig(s: &Settings) -> String {
    FLICKER_KEYS.iter().map(|k| s.get(k)).collect::<Vec<_>>().join("|")
}
