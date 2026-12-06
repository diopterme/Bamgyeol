// 화면 코드 검사: 훅 규칙(react-hooks) + 기본 JS 규칙. 타입·안 쓰는 값은 tsc(strict·noUnused*)가 맡음.
// 파서는 Babel: typescript-eslint 는 TypeScript 7(네이티브)을 아직 못 읽음.
import js from "@eslint/js";
import babelParser from "@babel/eslint-parser";
import reactHooks from "eslint-plugin-react-hooks";
import globals from "globals";

export default [
  { ignores: ["node_modules", "src-tauri", "package", "public"] },
  ...[
    ["**/*.{ts,js}", ["typescript"]],
    ["**/*.tsx", ["typescript", "jsx"]],
  ].map(([files, plugins]) => ({
    files: [files],
    languageOptions: {
      parser: babelParser,
      parserOptions: { requireConfigFile: false, babelOptions: { babelrc: false, configFile: false, parserOpts: { plugins } } },
      globals: { ...globals.browser },
    },
    plugins: { "react-hooks": reactHooks },
    rules: {
      ...js.configs.recommended.rules,
      ...reactHooks.configs.recommended.rules,
      // 타입 이름·타입만 쓰는 import 를 Babel 범위 분석이 못 봄 → tsc 가 같은 것을 더 정확히 잡음
      "no-undef": "off",
      "no-unused-vars": "off",
      "no-redeclare": "off",
      // "열린 원본·장이 바뀌면 칸 상태를 처음으로" 를 effect 에서 함. 렌더 중 바꾸기로 옮기면 그리는 차례가 달라져 화면이 흔들릴 수 있어
      // 이 규칙만 끔(나머지 React Compiler 규칙은 켬)
      "react-hooks/set-state-in-effect": "off",
    },
    linterOptions: { reportUnusedDisableDirectives: "error" },
  })),
];
