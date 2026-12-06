// HDR용 ICC(PQ·HLG)를 맥 CoreGraphics에서 꺼내 저장. 실행: swift make_icc.swift icc
import CoreGraphics
import Foundation
let names: [(String, CFString)] = [
  ("bt2020_pq", CGColorSpace.itur_2100_PQ), ("bt2020_hlg", CGColorSpace.itur_2100_HLG),
  ("p3_pq", CGColorSpace.displayP3_PQ), ("p3_hlg", CGColorSpace.displayP3_HLG),
]
for (n, cs) in names {
  let d = CGColorSpace(name: cs)!.copyICCData()! as Data
  try! d.write(to: URL(fileURLWithPath: CommandLine.arguments[1] + "/" + n + ".icc"))
}
