/**
 * @file SPIRVWebGPUPatch.h
 * @brief DXC 가 낸 SPIR-V 를 Tint 가 WebGPU 로 옮길 수 있는 모양으로 고칩니다. `ShaderCompiler` 가 WebGPU 타깃에만 부릅니다.
 * @details 이 파일을 바꾸면 쿠킹한 WGSL 이 낡는다 — 쿠킹 지문의 입력이다(`Config/Build/CookCodeInputs.json`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    /** @brief WebGPU 용 SPIR-V 패치입니다(바이트 배열을 제자리에서 고친다). 매직이 아니거나 깨진 모듈은 건드리지 않는다. */
    struct SW_API SPIRVWebGPUPatch
    {
        /**
         * @brief 저장 텍스처마다 셰이더가 하지 않는 접근을 장식으로 적습니다(쓰기만 하면 `NonReadable`, 읽기만 하면 `NonWritable`).
         * @details HLSL `RWTexture2D` 는 접근을 적지 않아 DXC 가 장식 없이 내고, Tint 는 장식이 없으면 `read_write` 로 옮긴다. WebGPU 는 읽고 쓰는 저장 텍스처를 r32 형식에서만 받아
         *          (https://www.w3.org/TR/webgpu/#plain-color-formats) 쓰기만 하는 rgba 출력까지 파이프라인 생성이 거절됐다. 접근은 모듈의 명령이 정하므로 셰이더가 따로 적지 않는다.
         *          한계: 이미지 변수를 함수 인자로 넘긴 접근은 따라가지 않는다 — DXC 는 모두 인라인한다.
         */
        static void apply( vector<uint8>& inoutBytecode );
    };
} // namespace sw
