/**
 * @file TextureBlockEncoder.h
 * @brief RGBA8 밉 하나를 모바일 압축 형식(ASTC LDR 4x4 · 6x6 · ETC2 RGBA8 · EAC R11 · RG11)으로 인코딩합니다. BC 는 DirectXTex 가 한다(`TextureImporter`).
 * @details ASTC 는 Arm astc-encoder(`-medium` 품질, 언리얼 · 유니티와 같은 인코더), ETC2 · EAC 는 etcpak 이 한다(둘 다 ThirdParty 오버레이 포트, 에디터 전용).
 *          두 라이브러리 모두 -march 없이 지어 빌드 기계와 상관없이 같은 블록을 낸다(astcenc 부동 소수 불변 · etcpak 스칼라 길) — 결과가 DDC 키로 쓰인다.
 *          행은 빈틈없이 이어져야 하고, 블록 크기로 나누어떨어지지 않는 가장자리 블록은 마지막 화소를 되풀이해 채운다(`RHITextureMipSpan::computeLayout` 과 같은 블록 수).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"

namespace sw
{
    class TaskSubsystem;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct TextureBlockEncoder
     * @brief 파일 머리말 참고.
     */
    struct TextureBlockEncoder
    {
        /** @brief 나눠 인코딩하는 띠 하나의 화소 행 수의 상한입니다. 4x4 블록의 배수이고, 높이가 다른 블록(ASTC 6x6)은 그 배수로 내려 쓴다. BC 압축의 띠(`TextureImporter` `BandCompressJob`)도 이 값을 쓴다. */
        static constexpr uint32 kBandRows = 64;
        static_assert( kBandRows % 4 == 0, "bands must cover whole 4x4 block rows" );

        /** @brief 이 인코더가 만드는 형식이면 true 입니다. */
        [[nodiscard]] static bool isEncodable( RHIFormat format );
        /**
         * @brief @p pRGBA(행 = 너비 × 4 바이트)를 @p format 으로 인코딩해 @p inoutBytes 끝에 더합니다. 인코더가 모르는 형식이면 오류를 남기고 false 입니다.
         * @details EAC R11 · RG11 은 R · RG 채널만 쓴다. 입력의 다른 채널은 버린다. 블록마다 독립이라 블록 행 단위 가로 띠로 잘라 @p pTaskManager 와 나눠 인코딩한다(결과 바이트는 같다).
         * @param pTaskManager 띠를 나눠 돌 작업 시스템(빌림, 워커에서 불려도 된다). nullptr 이면 이 스레드가 차례로 한다.
         */
        [[nodiscard]] static bool encodeMip( RHIFormat format, const uint8* pRGBA, uint32 width, uint32 height, vector<uint8>& inoutBytes, TaskSubsystem* pTaskManager = nullptr );
    };
} // namespace sw::editor
