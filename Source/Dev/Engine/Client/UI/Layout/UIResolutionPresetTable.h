/**
 * @file UIResolutionPresetTable.h
 * @brief 화면 해상도 견본 표(`engine/settings/uiresolutions.xml`)입니다. 에디터 UI 미리보기가 견본 목록으로 씁니다.
 * @details 유니티 Game 뷰의 해상도 목록 · Device Simulator, UMG 디자이너의 화면 크기 목록과 같은 자리입니다. 코드에 내장 견본이 없습니다 —
 *          표를 읽지 못하면 오류이고 목록이 빕니다. 읽는 곳이 에디터뿐이라 EngineDev 에 있다(엔진 기본 에셋 표는 형식 없는 경로만 든다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 해상도 견본 하나입니다(물리 픽셀). */
    REFLECT()
    struct SW_DEV_ENGINE_API UIResolutionPreset
    {
        REFLECT_BODY();

        PROPERTY( Meta = "NotLocalizable" )
        string _name{}; ///< 목록에 보이는 이름(에디터 UI 미리보기의 개발자 목록이라 번역하지 않는다)

        PROPERTY( Min = 1 )
        uint32 _width{};

        PROPERTY( Min = 1 )
        uint32 _height{};

        /// 이 기기가 알리는 안전 여백(왼쪽, 위, 오른쪽, 아래, 물리 픽셀 — 세로 방향 기준)입니다. 미리보기를 돌리면 변도 함께 돈다(`UIPreviewLogic::rotatePreset`).
        PROPERTY()
        float4 _safeInsets{};

        /// 기기의 화면 배율(DPI / 160 — Android density, 데스크톱 1)입니다. 배율 설정이 창 배율을 곱할 때 미리보기가 그 값으로 곱한다.
        PROPERTY( Min = 0.25, Max = 8.0 )
        float32 _contentScale{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 해상도 견본 표입니다. 목록을 처음 열 때의 견본은 `_defaultResolution` 이 이름으로 가리킨다. */
    REFLECT()
    struct SW_DEV_ENGINE_API UIResolutionPresetTable : public ReflectedXMLAsset<UIResolutionPresetTable>
    {
        REFLECT_BODY();

        PROPERTY()
        vector<UIResolutionPreset> _listResolution;

        /// 처음 여는 견본의 `_name` 입니다. 목록에 없는 이름이면 읽기 오류다(목록 차례로 정하지 않는다).
        PROPERTY( Required, Meta = "NotLocalizable" )
        string _defaultResolution{};

        /** @brief `_defaultResolution` 의 줄 번호입니다. `validate` 를 지난 표에서만 부른다(없으면 Debug 어서션, 줄 수를 돌려준다). */
        [[nodiscard]] uint32 findDefaultIndex() const;

        /**
         * @brief 빈 표면 오류입니다(`ReflectedXMLFile::finishAsset`). 원소의 `Min` · `Max` 는 `loadDesc` 가 본다(`PropertyConstraints::collectRangeErrors` 는 시퀀스 원소까지 본다).
         * @details 표 경로는 에디터 기본 에셋 표(`editor::EditorDefaultAssets::_uiResolutionPresets`)가 정한다. 코드에 경로를 두지 않는다.
         */
        void validate( ValidationContext& context ) const;
    };
} // namespace sw
