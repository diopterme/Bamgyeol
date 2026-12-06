// 화면 글 언어: OS(앱)·브라우저(원격) 첫 언어가 한국어면 한국어, 아니면 영어
export const KO = (navigator.languages?.[0] ?? navigator.language ?? "ko").toLowerCase().startsWith("ko");
export const t = (ko: string, en: string) => (KO ? ko : en);
