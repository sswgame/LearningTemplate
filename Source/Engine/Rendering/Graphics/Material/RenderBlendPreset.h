/**
 * @file RenderBlendPreset.h
 * @brief 데이터로 둔 블렌드 프리셋 표(`*.blendpresets.xml`)입니다. 파이프라인 XML 과 머티리얼 XML 이 이름으로 고릅니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 이름 붙은 블렌드 타깃 값 하나입니다. */
    REFLECT()
    struct SW_API RenderBlendPreset : public BlendTargetState
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name;
    };

    /**
     * @struct RenderBlendPresetTable
     * @brief 프리셋 표 파일 하나입니다. 기동이 `EngineDefaultAssets::_blendPresets` 를 한 번 읽어 두고(`EngineDefaultSettings`) 엔진이 내릴 때까지 둡니다(언리얼의 정적 블렌드 상태 · 유니티 쉐이더랩의 Blend 표기를 파일 한 벌로 모은 자리).
     */
    REFLECT()
    struct SW_API RenderBlendPresetTable
    {
        REFLECT_BODY();

        PROPERTY()
        vector<RenderBlendPreset> _listPreset;

        /** @brief 표 파일을 읽습니다(기동이 한 번 부른다). 못 읽으면 오류를 남기고 false 이며 기동이 멈춥니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );

        /**
         * @brief 이름으로 프리셋을 찾습니다. 여러 스레드에서 불러도 됩니다(머티리얼은 워커가 읽는다).
         * @return 없으면 nullptr 입니다. 부르는 쪽이 읽기 오류로 알린다(불투명으로 대신하지 않는다). 표를 못 읽은 실행은 기동에서 멈췄다.
         */
        [[nodiscard]] static const RenderBlendPreset* find( string_view name );
    };
} // namespace sw
