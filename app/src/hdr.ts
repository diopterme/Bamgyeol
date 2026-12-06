// HDR로 보기: WebGPU rgba16float 캔버스(display-p3, 톤 매핑 extended) — 기술 시험(gui_spike)에서 맥·윈도우 앱 안 HDR 확인한 방식.
// 그림은 뒤쪽이 이미 P3 확장 sRGB 반정밀 값으로 줌 → 여기서는 자리만 잡아 그대로 그림.

let devP: Promise<GPUDevice | null> | null = null;
export const gpuDevice = () =>
  (devP ??= (async () => {
    if (!("gpu" in navigator)) return null;
    const a = await navigator.gpu.requestAdapter();
    return a ? a.requestDevice() : null;
  })().catch(() => null));

/** 화면이 HDR 을 보여 줄 수 있나(모니터를 옮기면 바뀜) */
export const hdrScreen = () => matchMedia("(dynamic-range: high)").matches;

const SHADER = /* wgsl */ `
struct U { rect: vec4f };  // 그릴 자리(NDC: x0, y0, x1, y1)
@group(0) @binding(0) var<uniform> u: U;
@group(0) @binding(1) var smp: sampler;
@group(0) @binding(2) var tex: texture_2d<f32>;
struct V { @builtin(position) pos: vec4f, @location(0) uv: vec2f };
@vertex fn vs(@builtin(vertex_index) i: u32) -> V {
  let c = array(vec2f(0, 0), vec2f(1, 0), vec2f(0, 1), vec2f(1, 1));
  let q = c[i];
  var o: V;
  o.pos = vec4f(mix(u.rect.x, u.rect.z, q.x), mix(u.rect.y, u.rect.w, q.y), 0, 1);
  o.uv = q;
  return o;
}
@fragment fn fs(v: V) -> @location(0) vec4f { return textureSample(tex, smp, v.uv); }`;

export async function makeTexture(px: Uint8Array, w: number, h: number): Promise<GPUTexture | null> {
  const d = await gpuDevice();
  if (!d) return null;
  const t = d.createTexture({ size: [w, h], format: "rgba16float", usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST });
  d.queue.writeTexture({ texture: t }, px as Uint8Array<ArrayBuffer>, { bytesPerRow: w * 8 }, [w, h]);
  return t;
}

export type Item = { tex: GPUTexture; x: number; y: number; w: number; h: number; clipW?: number }; // css px, clipW = 왼쪽부터 이만큼만

export class HdrPainter {
  private ctx: GPUCanvasContext;
  private pipe: GPURenderPipeline;
  private smp: GPUSampler[];
  constructor(
    private c: HTMLCanvasElement,
    private d: GPUDevice,
  ) {
    this.ctx = c.getContext("webgpu")!;
    this.ctx.configure({ device: d, format: "rgba16float", colorSpace: "display-p3", alphaMode: "opaque", toneMapping: { mode: "extended" } });
    const m = d.createShaderModule({ code: SHADER });
    this.pipe = d.createRenderPipeline({
      layout: "auto",
      vertex: { module: m, entryPoint: "vs" },
      fragment: { module: m, entryPoint: "fs", targets: [{ format: "rgba16float" }] },
      primitive: { topology: "triangle-strip" },
    });
    this.smp = [d.createSampler({ magFilter: "linear", minFilter: "linear" }), d.createSampler({ magFilter: "nearest", minFilter: "linear" })];
  }

  draw(W: number, H: number, dpr: number, items: Item[], pixelated: boolean) {
    const { c, d } = this;
    const cw = Math.max(1, Math.round(W * dpr)),
      ch = Math.max(1, Math.round(H * dpr));
    if (c.width !== cw || c.height !== ch) {
      c.width = cw;
      c.height = ch;
    }
    const enc = d.createCommandEncoder();
    const pass = enc.beginRenderPass({
      colorAttachments: [
        { view: this.ctx.getCurrentTexture().createView(), loadOp: "clear", storeOp: "store", clearValue: { r: 0.027, g: 0.047, b: 0.09, a: 1 } },
      ],
    });
    pass.setPipeline(this.pipe);
    const ubs: GPUBuffer[] = [];
    for (const it of items) {
      const ub = d.createBuffer({ size: 16, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST });
      ubs.push(ub);
      const nx = (x: number) => (x / W) * 2 - 1,
        ny = (y: number) => 1 - (y / H) * 2;
      d.queue.writeBuffer(ub, 0, new Float32Array([nx(it.x), ny(it.y), nx(it.x + it.w), ny(it.y + it.h)]));
      const bg = d.createBindGroup({
        layout: this.pipe.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: { buffer: ub } },
          { binding: 1, resource: this.smp[pixelated ? 1 : 0] },
          { binding: 2, resource: it.tex.createView() },
        ],
      });
      const sw = it.clipW === undefined ? cw : Math.max(0, Math.min(cw, Math.round(it.clipW * dpr)));
      if (sw <= 0) continue;
      pass.setScissorRect(0, 0, sw, ch);
      pass.setBindGroup(0, bg);
      pass.draw(4);
    }
    pass.end();
    d.queue.submit([enc.finish()]);
    ubs.forEach(b => b.destroy()); // 낸 일은 끝까지 돌고 버퍼는 그 뒤에 풀림(그리기마다 새로 만들어 쌓이지 않게)
  }
}
