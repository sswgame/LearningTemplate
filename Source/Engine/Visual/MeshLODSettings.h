/**
 * @file MeshLODSettings.h
 * @brief 메시 LOD · 경계의 엔진 정책 값입니다(데이터 `engine/render/meshlod.xml`, 엔진 기본 에셋 `_meshLODSettings`).
 * @details 단계를 고르는 허용 화면 오차와 바꾸기 여유(`MeshLODSubsystem` · `gpu_cull.hlsl`), 스킨드 메시의 경계 여유(`SkeletalMeshComponent`)를 데이터로 둔다. 언리얼은 같은 값을
 *          콘솔 변수 · 에셋 설정(Nanite 의 허용 픽셀 오차 · 스켈레탈 메시 LOD Hysteresis · 컴포넌트 Bounds Scale)으로 둔다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    /** @struct MeshLODSettings @brief 메시 LOD · 경계 정책 표입니다(엔진 기본 데이터 하나 — 처음 물을 때 읽는다). */
    REFLECT()
    struct SW_API MeshLODSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Extra margin (ratio) the projected error needs below the tolerance before a mesh goes back to the finer level - stops LOD flicker at the threshold" )
        float32 _refineHysteresis{ 0.0f };
        PROPERTY( Min = 1.0, Tooltip = "Skinned mesh bounds = bind-pose bounds x this - animation moves vertices outside the bind pose, culling must not clip them" )
        float32 _skinnedBoundsScale{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Largest simplification error (pixels of a reference-height view) a LOD level may show on screen - the coarsest level within it is drawn" )
        float32 _maxErrorPixels{ 0.0f };
        PROPERTY( Min = 1.0, Tooltip = "View height (pixels) _maxErrorPixels is measured in - fixed so dynamic resolution does not move LOD levels" )
        float32 _referenceViewHeight{ 0.0f };

        /** @brief XML 을 읽고 검사합니다. 모르는 키 · 범위 밖 값 · 검사 실패는 오류이고 false 입니다(`ReflectedXMLFile::loadAssetFromDetachedText`). */
        [[nodiscard]] bool loadFromDetachedText( string_view xml, string_view sourceLabel );
        /** @brief 에셋 경로의 파일을 읽습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief `_refineHysteresis` · `_maxErrorPixels` 가 0 보다 크고 `_skinnedBoundsScale` · `_referenceViewHeight` 가 1 이상인지 봅니다. 어긋나면 @p context 에 오류를 적습니다. */
        void validate( ValidationContext& context ) const;
        /**
         * @brief 허용 화면 오차를 NDC 높이(화면 높이 = 2)로 바꾼 값입니다. `LODView::computeAllowedError` 와 GPU 컬링(`gpu_cull.hlsl`)이 이 값 하나를 쓴다.
         * @details 기준 높이의 픽셀로 재는 까닭은 동적 해상도(`RenderScaleAdjuster`)가 렌더 높이를 바꿀 때 단계가 따라 흔들리지 않게 하려는 것이다.
         */
        float32 computeErrorNDC() const { return 2.0f * _maxErrorPixels / _referenceViewHeight; }
        /** @brief 엔진 기본 표(`EngineDefaultAssets::_meshLODSettings`)를 한 번 읽어 돌려줍니다. 읽지 못하면 오류로 멈춘다(값이 없으면 단계 · 컬링이 정해지지 않는다). */
        static const MeshLODSettings& getDefault();
    };
} // namespace sw
