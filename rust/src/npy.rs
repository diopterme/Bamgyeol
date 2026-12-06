//! 분석 결과 저장: numpy .npy (파이썬에서 np.load 로 바로 비교할 수 있게). 이 크레이트가 쓴 파일만 읽음.
use std::fs;

use crate::engine::Result;

pub trait Elem: Copy {
    const DESCR: &'static str;
    const SIZE: usize;
    fn put(self, out: &mut Vec<u8>);
    fn get(b: &[u8]) -> Self;
}
impl Elem for f64 {
    const DESCR: &'static str = "<f8";
    const SIZE: usize = 8;
    fn put(self, out: &mut Vec<u8>) {
        out.extend_from_slice(&self.to_le_bytes())
    }
    fn get(b: &[u8]) -> Self {
        f64::from_le_bytes(b.try_into().unwrap())
    }
}
impl Elem for f32 {
    const DESCR: &'static str = "<f4";
    const SIZE: usize = 4;
    fn put(self, out: &mut Vec<u8>) {
        out.extend_from_slice(&self.to_le_bytes())
    }
    fn get(b: &[u8]) -> Self {
        f32::from_le_bytes(b.try_into().unwrap())
    }
}
impl Elem for u8 {
    const DESCR: &'static str = "|u1";
    const SIZE: usize = 1;
    fn put(self, out: &mut Vec<u8>) {
        out.push(self)
    }
    fn get(b: &[u8]) -> Self {
        b[0]
    }
}
impl Elem for half::f16 {
    const DESCR: &'static str = "<f2";
    const SIZE: usize = 2;
    fn put(self, out: &mut Vec<u8>) {
        out.extend_from_slice(&self.to_le_bytes())
    }
    fn get(b: &[u8]) -> Self {
        half::f16::from_le_bytes(b.try_into().unwrap())
    }
}

pub fn write<T: Elem>(path: &str, shape: &[usize], data: &[T]) -> Result<()> {
    assert_eq!(shape.iter().product::<usize>(), data.len());
    let dims: Vec<String> = shape.iter().map(|d| d.to_string()).collect();
    let shape_txt = if dims.len() == 1 { format!("({},)", dims[0]) } else { format!("({})", dims.join(", ")) };
    let mut header = format!("{{'descr': '{}', 'fortran_order': False, 'shape': {}, }}", T::DESCR, shape_txt);
    while (10 + header.len() + 1) % 64 != 0 {
        header.push(' ');
    }
    header.push('\n');
    let mut out = b"\x93NUMPY\x01\x00".to_vec();
    out.extend_from_slice(&(header.len() as u16).to_le_bytes());
    out.extend_from_slice(header.as_bytes());
    for &v in data {
        v.put(&mut out);
    }
    fs::write(path, out).map_err(|e| crate::t!("{path} 저장 실패: {e}", "Could not save {path}: {e}"))
}

/// (모양, 값)
pub fn read<T: Elem>(path: &str) -> Result<(Vec<usize>, Vec<T>)> {
    let b = fs::read(path).map_err(|e| crate::t!("{path} 를 못 읽음: {e}", "Could not read {path}: {e}"))?;
    let (shape, at) = header::<T>(path, &b)?;
    let body = &b[at..];
    let n: usize = shape.iter().product();
    if body.len() != n * T::SIZE {
        return Err(crate::t!("{path}: npy 형식이 아닙니다", "{path}: not an npy file"));
    }
    Ok((shape, body.chunks_exact(T::SIZE).map(T::get).collect()))
}

/// 첫 축의 [start, start+count) 만 읽음(큰 밝기 파일에서 구간만) → (전체 모양, 그 구간 값). 구간이 넘치면 오류
pub fn read_rows<T: Elem>(path: &str, start: usize, count: usize) -> Result<(Vec<usize>, Vec<T>)> {
    use std::io::{Read, Seek, SeekFrom};
    let mut f = fs::File::open(path).map_err(|e| crate::t!("{path} 를 못 읽음: {e}", "Could not read {path}: {e}"))?;
    let mut head = vec![0u8; 10];
    f.read_exact(&mut head).map_err(|e| crate::t!("{path} 를 못 읽음: {e}", "Could not read {path}: {e}"))?;
    let hl = u16::from_le_bytes([head[8], head[9]]) as usize;
    head.resize(10 + hl, 0);
    f.read_exact(&mut head[10..]).map_err(|e| crate::t!("{path} 를 못 읽음: {e}", "Could not read {path}: {e}"))?;
    let (shape, at) = header::<T>(path, &head)?;
    let row: usize = shape.iter().skip(1).product();
    let len = f.metadata().map_err(|e| format!("{path}: {e}"))?.len() as usize;
    if shape.is_empty() || len != at + shape.iter().product::<usize>() * T::SIZE {
        return Err(crate::t!("{path}: npy 형식이 아닙니다", "{path}: not an npy file"));
    }
    if start + count > shape[0] {
        return Err(crate::t!(
            "{path}: 첫 축 {} 보다 긴 구간({start}+{count})",
            "{path}: range ({start}+{count}) is longer than the first axis {}",
            shape[0]
        ));
    }
    f.seek(SeekFrom::Start((at + start * row * T::SIZE) as u64)).map_err(|e| format!("{path}: {e}"))?;
    let mut body = vec![0u8; count * row * T::SIZE];
    f.read_exact(&mut body).map_err(|e| crate::t!("{path} 를 못 읽음: {e}", "Could not read {path}: {e}"))?;
    Ok((shape, body.chunks_exact(T::SIZE).map(T::get).collect()))
}

/// 머리 읽기 → (모양, 값이 시작하는 자리)
fn header<T: Elem>(path: &str, b: &[u8]) -> Result<(Vec<usize>, usize)> {
    let bad = || crate::t!("{path}: npy 형식이 아닙니다", "{path}: not an npy file");
    if b.len() < 10 || &b[..6] != b"\x93NUMPY" {
        return Err(bad());
    }
    let hl = u16::from_le_bytes([b[8], b[9]]) as usize;
    let header = std::str::from_utf8(b.get(10..10 + hl).ok_or_else(bad)?).map_err(|_| bad())?;
    if !header.contains(T::DESCR) {
        return Err(crate::t!("{path}: 값 형식이 {} 가 아닙니다", "{path}: value type is not {}", T::DESCR));
    }
    // 열 우선(Fortran) 파일을 줄 우선으로 읽으면 지도가 엇갈림 → 막음
    if header.contains("'fortran_order': True") {
        return Err(crate::t!(
            "{path}: 열 우선(fortran_order) 파일은 못 읽습니다",
            "{path}: column-major (fortran_order) files are not supported"
        ));
    }
    let inner = header.split("'shape': (").nth(1).and_then(|s| s.split(')').next()).ok_or_else(bad)?;
    let shape: Vec<usize> =
        inner.split(',').map(str::trim).filter(|s| !s.is_empty()).map(|s| s.parse().map_err(|_| bad())).collect::<Result<_>>()?;
    Ok((shape, 10 + hl))
}

#[cfg(test)]
mod tests {
    #[test]
    fn round_trip() {
        let p = std::env::temp_dir().join("vn_npy_test.npy");
        let p = p.to_str().unwrap();
        super::write(p, &[2, 3], &[1.0f64, 2.0, 3.0, 4.0, 5.0, 6.5]).unwrap();
        let (s, v) = super::read::<f64>(p).unwrap();
        assert_eq!(s, vec![2, 3]);
        assert_eq!(v[5], 6.5);
        let (s, v) = super::read_rows::<f64>(p, 1, 1).unwrap();
        assert_eq!((s, v), (vec![2, 3], vec![4.0, 5.0, 6.5]));
        assert!(super::read_rows::<f64>(p, 1, 2).is_err());
        let mut b = std::fs::read(p).unwrap();
        let at = b.windows(5).position(|w| w == b"False").unwrap();
        b[at..at + 5].copy_from_slice(b"True ");
        std::fs::write(p, &b).unwrap();
        assert!(super::read::<f64>(p).unwrap_err().contains("fortran"));
    }
}
