/**
 * @file MaterialGraphCompileResult.h
 * @brief 머티리얼 그래프를 HLSL 과 머티리얼 칸으로 바꾸는 컴파일러입니다: 위상 정렬 → 형식 검사 → HLSL 조각 펼치기. 개발 전용(`Dev/`)이며 로그를 남기지 않고 문제를 값으로 돌려줍니다.
 * @details 낸 HLSL 은 손으로 쓴 머티리얼 셰이더와 같은 길(순열 · `SW_MATERIAL` · 리플렉션 · 네 백엔드 교차 컴파일)을 지난다. 언리얼도 그래프를 HLSL 로 번역해 셰이더 컴파일러에 넘긴다(기억에 의존).
 *          편집기는 고칠 때마다 부르므로 문제를 로그로 내지 않고 노드에 붙인다 — 로그는 쿠킹 · 저장(`MaterialGraphCooker`)이 남긴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/System/Config/ConfigFileID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MaterialGraphDef;
    struct MaterialGraphNodeDef;
    class MaterialGraphNodeLibrary;

    /** @struct MaterialGraphLayerLimits @brief 머티리얼 층의 상한입니다. 층마다 칸 · 텍스처 표본 · 섞기 줄이 늘어 셰이더 비용의 상한을 데이터로 둔다. */
    REFLECT()
    struct SW_DEV_TOOLS_API MaterialGraphLayerLimits
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<MaterialGraphLayerLimits> kConfigFile{ kDevConfigFile, "_materialLayers" };

        PROPERTY( Required, Min = 1 )
        uint32 _maxLayerCount{ 0 }; ///< 머티리얼 하나의 층 수
        PROPERTY( Required, Min = 1, Max = 4 )
        uint32 _maxMaskChannelCount{ 0 }; ///< 마스크 텍스처(`_layerMask`)에서 쓸 수 있는 채널 수(R 부터)
    };

    /** @brief 컴파일 문제 하나입니다. 어느 노드인지 늘 적습니다(하위 그래프 안이면 `바깥/안`). */
    struct MaterialGraphIssue
    {
        string _nodeName;
        string _id;      ///< 로그 · 테스트가 쓰는 짧은 이름(`Cycle` · `MissingPin` · `TypeMismatch` …)
        string _message; ///< 사람이 읽는 글(영어 한 줄)
    };

    /** @brief 편집기가 그리는 핀 하나입니다. */
    struct MaterialGraphPinInfo
    {
        string                 _name;
        MaterialGraphValueType _type{ MaterialGraphValueType::Invalid };
        string                 _default; ///< 잇지 않았을 때의 선언 기본값(입력 핀만). 비면 없다
    };

    /** @brief 컴파일 결과입니다. `_listIssue` 가 비어야 `_hlsl` 을 쓸 수 있습니다. */
    struct SW_DEV_TOOLS_API MaterialGraphCompileResult
    {
        /** @brief 생성된 머티리얼 칸 하나(파라미터 노드 · 텍스처 노드)입니다. */
        struct Field
        {
            string               _name;
            string               _hlslType;
            string               _defaultValue;
            string               _assetPath;
            MaterialPropertyType _propertyType{ MaterialPropertyType::Unknown }; ///< 글로는 `makeMaterialText` 가 `MaterialPacking::typeToString` 으로 낸다
            float32              _min{ 0.0f };
            float32              _max{ 1.0f };
            bool                 _bSRGB{ true };
        };

        string                     _hlsl;
        vector<Field>              _listProperty;
        vector<MaterialGraphIssue> _listIssue;
        uint32                     _contentHash{ 0 }; ///< `_hlsl` 의 해시 — 셰이더 파일 이름에 든다. 새 내용은 새 경로라 옛 PSO · 리플렉션이 섞이지 않는다
        bool                       _bEmissive{ false };
        ShadingModelID             _shadingModel{ ShadingModelID::DefaultLit }; ///< 출력 노드의 설정 `ShadingModel`(G버퍼 번호 표 한 벌). 코트판(_COAT)은 픽셀마다 ClearCoat 핀이 고른다
        bool                       _bPostProcess{ false };

        /**
         * @brief @p graph 를 컴파일합니다. 순환 · 끊긴 필수 핀 · 형식 불일치 · 모르는 종류 · 없는 노드는 노드 이름과 함께 @p outResult 의 문제가 됩니다.
         * @details 전역 상태를 바꾸지 않으므로 워커에서 불러도 된다(하위 그래프 · 붙여 넣는 파일은 읽는다).
         * @param types 그래프가 쓰는 노드 종류 표입니다(엔진 등록 + 읽은 팩 종류).
         * @param sourceName 생성물 머리말에 적을 그래프의 에셋 id 입니다(내용 해시에 든다).
         * @return 문제가 없으면 true 입니다.
         */
        [[nodiscard]] static bool compile( const MaterialGraphDef& graph, const MaterialGraphNodeLibrary& types, string_view sourceName, MaterialGraphCompileResult& outResult );
        /** @brief @p graph 가 `Output` 없이 `GraphOutput` 만 가지면(하위 그래프) true 입니다. 혼자서는 머티리얼이 되지 않습니다. */
        [[nodiscard]] static bool isSubgraph( const MaterialGraphDef& graph, const MaterialGraphNodeLibrary& types );
        /** @brief 생성된 베이스 머티리얼의 글입니다(`.gen.material`). */
        [[nodiscard]] static string makeMaterialText( const MaterialGraphCompileResult& result, string_view materialName, string_view shaderPath, string_view sourceName );
        /**
         * @brief 노드 @p node 의 핀을 모읍니다. 종류 표 @p types 의 선언이고, 하위 그래프 노드는 그 그래프의 `GraphInput` · `GraphOutput` 입니다(그 파일을 읽는다).
         * @return 종류를 모르거나 하위 그래프를 읽지 못하면 false 입니다(읽기가 오류를 남긴다).
         */
        [[nodiscard]] static bool collectNodePins( const MaterialGraphNodeDef& node, const MaterialGraphNodeLibrary& types, vector<MaterialGraphPinInfo>& outListInput, vector<MaterialGraphPinInfo>& outListOutput );
    };
} // namespace sw
