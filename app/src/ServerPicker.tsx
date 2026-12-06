// 원격 고르기 창: 서버 드라이브를 훑어 폴더·파일을 고름(앱의 운영체제 고르기 창 자리)
import { useCallback, useEffect, useState } from "react";
import { REMOTE, invoke, setPicker, type PickReq } from "./api";
import { Icon } from "./icons";
import { t } from "./i18n";

type Entry = { name: string; path: string };
type Listing = { path: string | null; parent: string | null; sep: string; dirs: Entry[]; files: Entry[] };

let lastDir: string | null = null; // 다음에 열 때 마지막으로 본 폴더부터(처음은 집)
let asked = 0; // 빨리 여러 번 누르면 마지막에 누른 폴더만 보여 줌

type Req = PickReq & { done: (p: string | null) => void };

/** 서버 폴더 목록 받기(빨리 여러 번 누르면 마지막 것만) */
function useListing() {
  const [ls, setLs] = useState<Listing | null>(null);
  const [err, setErr] = useState("");
  const [busy, setBusy] = useState(false);
  const go = useCallback((path: string | null) => {
    const n = ++asked;
    setErr("");
    setBusy(true);
    invoke<Listing>("list_dir", { path })
      .then(l => {
        if (n === asked) {
          setLs(l);
          lastDir = l.path;
        }
      })
      .catch(e => {
        if (n === asked) setErr(String(e));
      })
      .finally(() => {
        if (n === asked) setBusy(false);
      });
  }, []);
  return { ls, err, busy, go };
}

/** 폴더·파일 목록(고를 수 없는 파일은 흐리게) */
function PickList({
  req,
  ls,
  busy,
  go,
  finish,
  setName,
}: {
  req: Req;
  ls: Listing | null;
  busy: boolean;
  go: (p: string) => void;
  finish: (p: string) => void;
  setName: (n: string) => void;
}) {
  const fits = (n: string) => !req.exts || req.exts.some(x => n.toLowerCase().endsWith("." + x));
  return (
    <div className={"spk-list" + (busy ? " busy" : "")}>
      {busy && <div className="spk-wait sub small">{t("불러오는 중이에요…", "Loading…")}</div>}
      {ls?.dirs.map(d => (
        <button key={d.path} className="spk-dir" onClick={() => go(d.path)}>
          <Icon name="open" />
          {d.name}
        </button>
      ))}
      {ls?.files.map(f =>
        fits(f.name) && req.mode !== "dir" ? (
          <button key={f.path} className="spk-file" onClick={() => (req.mode === "save" ? setName(f.name) : finish(f.path))}>
            {f.name}
          </button>
        ) : (
          <div key={f.path} className="spk-file off">
            {f.name}
          </div>
        ),
      )}
      {ls && !busy && !ls.dirs.length && !ls.files.length && <div className="sub">{t("비어 있음", "Empty")}</div>}
    </div>
  );
}

type Foot = { req: Req; here: string | null; sep: string; name: string; setName: (n: string) => void; finish: (p: string | null) => void };

/** 아래 줄: 저장 이름 + 취소 + 이 폴더 고르기·저장 */
function PickFoot({ req, here, sep, name, setName, finish }: Foot) {
  const join = (dir: string, n: string) => (dir.endsWith(sep) ? dir : dir + sep) + n;
  return (
    <div className="row spk-foot">
      {req.mode === "save" && <input className="spk-name" value={name} onChange={e => setName(e.target.value)} placeholder={t("파일 이름", "File name")} />}
      <span className="sp" />
      <button className="btn" onClick={() => finish(null)}>
        {t("취소", "Cancel")}
      </button>
      {req.mode === "dir" && (
        <button className="btn pri" disabled={!here} onClick={() => finish(here)}>
          {t("이 폴더 고르기", "Choose this folder")}
        </button>
      )}
      {req.mode === "save" && (
        <button className="btn pri" disabled={!here || !name.trim()} onClick={() => finish(join(here!, name.trim()))}>
          {t("저장", "Save")}
        </button>
      )}
    </div>
  );
}

export function ServerPicker() {
  const [req, setReq] = useState<Req | null>(null);
  const [name, setName] = useState("");
  const { ls, err, busy, go } = useListing();

  useEffect(() => {
    if (!REMOTE) return;
    setPicker(
      r =>
        new Promise(done => {
          setReq({ ...r, done });
          setName(r.name ?? "");
          go(lastDir ?? "~");
        }),
    );
    return () => setPicker(null);
  }, [go]);

  if (!req) return null;
  const finish = (p: string | null) => {
    req.done(p);
    setReq(null);
  };
  const here = ls?.path ?? null;

  return (
    <div className="spk-back" onClick={() => finish(null)}>
      <div className="spk card" onClick={e => e.stopPropagation()}>
        <h4>
          {req.title}
          <span className="sub small">{t("서버의 드라이브", "Server drives")}</span>
        </h4>
        <div className="row spk-path">
          <button className="btn sm" disabled={!here} onClick={() => go(ls?.parent ?? null)}>
            {t("↑ 위로", "↑ Up")}
          </button>
          <button className="btn sm" disabled={!here} onClick={() => go(null)}>
            {t("맨 위", "Top")}
          </button>
          <span className="spk-here" title={here ?? ""}>
            {here ?? t("드라이브", "Drives")}
          </span>
        </div>
        {err && <div className="errline">{err}</div>}
        <PickList req={req} ls={ls} busy={busy} go={go} finish={finish} setName={setName} />
        <PickFoot req={req} here={here} sep={ls?.sep ?? ""} name={name} setName={setName} finish={finish} />
      </div>
    </div>
  );
}
