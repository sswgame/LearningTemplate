/**
 * @file LTCTable.h
 * @brief 면광원 LTC 표(GGX 반사 엽에 맞춘 선형 변환 코사인)입니다. 프로브 버퍼(t13)에 붙어 셰이더(lighting.hlsli RectLight)가 읽는다.
 * @details 칸 (열 = 지각 거칠기 r, 행 = sqrt(1 - N·V)) 이 `kSize` × `kSize` 이고, 칸 하나가 float4 둘이다(행 → 열 차례).
 *            [0] 역행렬 M⁻¹ 의 (m00, m02, m20, m22). 시선 틀(x = 시선을 면에 내린 방향, z = 노멀)에서 M⁻¹ = [[m00, 0, m02], [0, 1, 0], [m20, 0, m22]] 이다.
 *            [1] (n, f, 0, 0). 슐릭 프레넬의 반사율은 F0 · n + (1 - F0) · f 다.
 *          값은 `Scripts/content_baking/make_ltc_table.py` 가 Heitz · Dupuy · Hill · Neubelt 2016 의 식으로 맞춘 것이다(LTCTableData.generated.inl). 저자 공개 데이터는 BSD 계열 조건이라 쓰지 않았다.
 *          언리얼(LTCMat · LTCAmp 시스템 텍스처) · 유니티 HDRP(LTC 표 텍스처 배열)는 텍스처로 두지만, 여기서는 에뮬 백엔드의 엔진 텍스처 칸을 늘리지 않으려고
 *          반사 프로브 텍셀과 같은 버퍼에 둔다(웹 포워드는 단계 텍스처 16 이 이미 찼다). 쌍선형은 셰이더가 직접 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    /**
     * @struct LTCTable
     * @brief LTC 표의 배치와 값입니다. 값은 컴파일된 상수라 읽기만 한다.
     */
    struct SW_API LTCTable
    {
        static constexpr uint32 kSize          = shaderslot::kLTCTableSize;
        static constexpr uint32 kFloat4PerCell = shaderslot::kLTCFloat4PerCell;
        static constexpr uint32 kFloat4Count   = kSize * kSize * kFloat4PerCell;

        /** @brief 칸 (@p column 거칠기, @p row 시선 각)의 첫 원소 번호입니다. */
        static constexpr uint32 computeCellElement( uint32 column, uint32 row ) { return ( row * kSize + column ) * kFloat4PerCell; }
        /** @brief 원소 @p index(0..`kFloat4Count`-1)입니다. */
        [[nodiscard]] static float4 getElement( uint32 index );
    };
} // namespace sw
