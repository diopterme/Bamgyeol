// 꽉 찬 아이콘. .kn/.kf = 바탕색으로 파낸 선·면
const IC = {
  open: [
    "0 0 24 24",
    `<path d="M3 6.5A1.5 1.5 0 0 1 4.5 5H9l2 2.2h8.5A1.5 1.5 0 0 1 21 8.7v9.8a1.5 1.5 0 0 1-1.5 1.5h-15A1.5 1.5 0 0 1 3 18.5z"/><path class="kn" d="M3.5 9.5h17"/>`,
  ],
  prep: [
    "0 0 24 24",
    `<circle cx="10.5" cy="10.5" r="7"/><path class="st" d="M15.6 15.6l5 5"/><path class="kn" d="M7.2 10.8c1-1.8 2.2-1.8 3.3 0s2.2 1.8 3.3 0"/>`,
  ],
  adj: [
    "0 0 24 24",
    `<path class="st" d="M4 7h16M4 12h16M4 17h16" style="stroke-width:1.8"/><circle cx="9" cy="7" r="3"/><circle cx="15" cy="12" r="3"/><circle cx="7" cy="17" r="3"/>`,
  ],
  save: [
    "0 0 24 24",
    `<path class="st" d="M12 3.5v9.5M7.8 9.2l4.2 4.2 4.2-4.2"/><path d="M3.5 15h5l1.6 2h3.8l1.6-2h5v4.2A1.3 1.3 0 0 1 19.2 20.5H4.8A1.3 1.3 0 0 1 3.5 19.2z"/>`,
  ],
  set: [
    "0 0 24 24",
    `<path d="M10.3 3h3.4l.5 2.4 1.7.9 2.3-.9 1.7 2.9-1.8 1.6v2.2l1.8 1.6-1.7 2.9-2.3-.9-1.7.9-.5 2.4h-3.4l-.5-2.4-1.7-.9-2.3.9-1.7-2.9 1.8-1.6v-2.2L4.1 8.3l1.7-2.9 2.3.9 1.7-.9z"/><circle class="kf" cx="12" cy="12" r="2.8"/>`,
  ],
  split: [
    "0 0 36 22",
    `<rect class="lt" x="1" y="1" width="34" height="20" rx="2.5"/><rect x="1" y="1" width="17" height="20" rx="2.5"/><path class="kn" d="M18 0v22" style="stroke-width:2"/>`,
  ],
  side: ["0 0 36 22", `<rect x="1" y="1" width="16" height="20" rx="2.5"/><rect class="lt" x="19" y="1" width="16" height="20" rx="2.5"/>`],
  single: ["0 0 36 22", `<rect x="1" y="1" width="34" height="20" rx="2.5"/>`],
  removed: [
    "0 0 36 22",
    `<rect x="1" y="1" width="34" height="20" rx="2.5"/><g class="kf"><circle cx="7" cy="6" r="1.4"/><circle cx="14" cy="13" r="1.4"/><circle cx="22" cy="7" r="1.4"/><circle cx="29" cy="15" r="1.4"/><circle cx="10" cy="17" r="1.4"/><circle cx="26" cy="11" r="1.4"/><circle cx="18" cy="4.5" r="1.4"/></g>`,
  ],
  eye: ["0 0 24 16", `<path d="M1 8C5 .5 19 .5 23 8 19 15.5 5 15.5 1 8Z"/><circle class="kf" cx="12" cy="8" r="4"/><circle cx="12" cy="8" r="2.2"/>`],
  play: ["0 0 24 24", `<path d="M7 4.6v14.8a.8.8 0 0 0 1.2.7L19.6 12.7a.8.8 0 0 0 0-1.4L8.2 3.9A.8.8 0 0 0 7 4.6z"/>`],
  timer: [
    "0 0 24 24",
    `<circle cx="12" cy="13.5" r="8.2"/><path class="kn" d="M12 13.5V9.4" style="stroke-width:2"/><path class="st" d="M10 2.8h4M18.6 6.4l1.4-1.4"/>`,
  ],
  send: ["0 0 24 24", `<path class="st" d="M4 6h12M4 11h12M4 16h6.5M14 16h6.5M17.5 12.6l3.4 3.4-3.4 3.4"/>`],
  mine: ["0 0 24 24", `<path d="M6.5 4.6A1.1 1.1 0 0 1 7.6 3.5h8.8a1.1 1.1 0 0 1 1.1 1.1V20.5l-5.5-4-5.5 4z"/>`],
} satisfies Record<string, [string, string]>;

export type IconName = keyof typeof IC;
export function Icon({ name, className = "ic" }: { name: IconName; className?: string }) {
  const [vb, body] = IC[name];
  return (
    <svg className={className} viewBox={vb}>
      <g className="fi" dangerouslySetInnerHTML={{ __html: body }} />
    </svg>
  );
}
