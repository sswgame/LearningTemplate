/**
 * @file MaterialGraphNodeRegistry.h
 * @brief 머티리얼 그래프 노드 종류의 등록표입니다. 새 노드는 `SW_MATERIAL_GRAPH_NODE` 한 줄이고(`MaterialGraphNodes.cpp`), 컴파일러와 편집기 메뉴가 이 표를 읽습니다.
 * @details 글은 짧은 기호로 적는다(문법은 `docs/agents/Rendering.md "머티리얼 그래프"`). 등록은 정적 초기화에서 글 조각(`string_view`)만 나눠 힙을 쓰지 않는다.
 *          C++ 등록은 엔진 안에만 둔다. 팩 쿠킹은 게임 모듈을 올리기 전에 돌아(`HeadlessSubsystem::runCookTask`) 키트 · 게임의 등록을 보지 못한다.
 *          게임 · 키트의 노드 종류는 팩 안의 선언 파일(`*.matnodes.xml`, `MaterialGraphNodeLibrary`)에 같은 선언 글로 적고, 읽은 동안 이 등록표에 오른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Rendering/Graphics/Material/MaterialDef.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 그래프 값의 형식입니다. 벡터 네 칸의 수는 값 그대로입니다(`getComponentCount`). */
    ENUM()
    enum class MaterialGraphValueType : uint8
    {
        Invalid = 0,
        Float   = 1,
        Float2  = 2,
        Float3  = 3,
        Float4  = 4,
        Any     = 5, ///< 이어진 입력의 가장 큰 형식을 따른다(float 는 어느 벡터로든 넓어진다). 다른 크기의 벡터가 섞이면 오류다
        String  = 6, ///< 이름 · 글 설정(수치가 아니다)
        Asset   = 7, ///< 에셋 참조 설정(`guid:<32자>` 나 경로). 컴파일이 지금 경로로 풀고 편집기는 경로로 보인다
    };

    /** @brief 노드 종류가 컴파일에서 맡는 역할입니다. */
    ENUM()
    enum class MaterialGraphNodeRole : uint8
    {
        Snippet,     ///< HLSL 조각을 펼친다(상수 · 산술 · 파라미터 · 텍스처)
        Output,      ///< 머티리얼 출력. 입력 핀 이름이 표면 칸이다(`material_graph.hlsli` 의 `MaterialGraphOutput`)
        Subgraph,    ///< 하위 그래프를 펼쳐 넣는다. 핀은 그 그래프의 `GraphInput` · `GraphOutput` 이다
        GraphInput,  ///< 하위 그래프의 입력 핀 선언(설정 `Name` · `Type`)
        GraphOutput, ///< 하위 그래프의 출력 핀 선언(설정 `Name`, 입력 `Value`)
        Layer,       ///< 머티리얼 층 — 층 그래프(`_subgraph`)를 펼쳐 출력 위에 마스크로 얹는다. 머티리얼 그래프에만 둔다(`docs/agents/Rendering.md "머티리얼 그래프"` 의 층)
        Custom,      ///< 손으로 쓴 HLSL 함수. 입력 핀 · 출력 형식은 노드 값(`Inputs` · `Output`)이고, 본문은 `Body`(Custom) 또는 `.hlsli` 파일의 `Function`(CustomFunction)이다
    };

    /**
     * @brief 노드 종류를 둘 수 있는 그래프입니다. 등록이 선언하고 컴파일은 종류 이름 · 메뉴 묶음 글을 보지 않는다.
     * @details 언리얼 머티리얼의 Material Domain(Surface · Post Process)과 그 영역에서만 쓰는 SceneTexture 노드 자리다.
     */
    ENUM()
    enum class MaterialGraphNodeDomain : uint8
    {
        Any = 0,     ///< 표면 · 후처리 그래프 어디에나 둔다. 출력 노드면 표면 출력(`MaterialGraphOutput`)이다
        PostProcess, ///< 후처리 그래프에만 둔다(화면 입력). 출력 노드면 그 그래프가 후처리 머티리얼이다(`PostProcessGraphOutput`)
    };

    /** @brief 입력 핀 선언 하나입니다. `Name:type`, 필수면 `!`, 기본이 있으면 `=수치` 또는 `=HLSL 식`. */
    struct MaterialGraphInputInfo
    {
        string_view            _name;
        string_view            _default; ///< 잇지 않았을 때의 값. 비면 없다
        MaterialGraphValueType _type{ MaterialGraphValueType::Invalid };
        bool                   _bRequired{ false };
    };

    /** @brief 출력 핀 선언 하나입니다. `Name:type=HLSL 식`. 식의 `$Name` 은 입력 핀 또는 앞선 출력 핀, `%Name` 은 설정입니다. */
    struct MaterialGraphOutputInfo
    {
        string_view            _name;
        string_view            _expression;
        MaterialGraphValueType _type{ MaterialGraphValueType::Invalid };
    };

    /** @brief 설정 선언 하나입니다. `Name:type=기본값`. 잇지 못하는 값이고 노드 값(`_listValue`)에 적습니다. */
    struct MaterialGraphSettingInfo
    {
        string_view            _name;
        string_view            _default;
        MaterialGraphValueType _type{ MaterialGraphValueType::Invalid };
    };

    /**
     * @class MaterialGraphNodeType
     * @brief 노드 종류 하나입니다. 파일 범위 정적 객체로 두면(`SW_MATERIAL_GRAPH_NODE`) 등록표에 오르고, 사라질 때 내려갑니다.
     */
    class SW_DEV_TOOLS_API MaterialGraphNodeType
    {
    public:
        static constexpr uint32 kMaxInput   = 24; ///< 출력 노드가 셰이딩 모델 12 종의 칸을 다 받는다(언리얼 머티리얼 출력 핀 수와 비슷하다)
        static constexpr uint32 kMaxOutput  = 6;
        static constexpr uint32 kMaxSetting = 6;

        /**
         * @param pName 종류 이름(파일의 `_type`)
         * @param pCategory 메뉴 묶음
         * @param pInputs 입력 핀, `|` 로 나눈다
         * @param pOutputs 출력 핀, `|` 로 나눈다
         * @param pSettings 설정, `|` 로 나눈다
         * @param pParameter 이 노드가 머티리얼 칸이 되면 `HLSL 형식:프로퍼티 형식`(`float4:Color`). 설정 `Parameter` 가 칸 이름이고 식의 `%Parameter` 가 그 칸을 읽는다. 아니면 빈 글
         * @param role 컴파일에서 맡는 역할
         * @param pInclude 식이 부르는 함수가 든 `.hlsli` 에셋 경로. 이 종류를 쓰는 머티리얼에 한 번 붙여 넣는다. 없으면 빈 글
         * @param pSource 이 종류를 선언한 팩 파일(`*.matnodes.xml`). 엔진 등록은 빈 글
         * @param domain 둘 수 있는 그래프(`MaterialGraphNodeDomain`)
         * @details `noexcept`: 정적 초기화에서 불린다. 글 해석은 자리(`find` 결과)를 확인한 뒤에만 `substr` 해 `out_of_range` 가 나지 않고, 틀린 선언은 던지지 않고 `findProblem` 에 남긴다.
         *          남는 길은 구독 등록의 메모리 부족뿐이다(`StaticAutoRegisterSite`).
         */
        MaterialGraphNodeType( const utf8* pName, const utf8* pCategory, const utf8* pInputs, const utf8* pOutputs, const utf8* pSettings, const utf8* pParameter, MaterialGraphNodeRole role,
                               const utf8* pInclude = "", const utf8* pSource = "", MaterialGraphNodeDomain domain = MaterialGraphNodeDomain::Any ) noexcept;
        MaterialGraphNodeType( const MaterialGraphNodeType& )            = delete;
        MaterialGraphNodeType& operator=( const MaterialGraphNodeType& ) = delete;

        static constexpr const utf8* kEntryType = "Material graph node type";

        const utf8* getEntryName() const { return _pName; }
        /** @brief 등록표입니다(등록 순서). 정적 초기화 순서에 기대지 않게 함수 지역 정적이다. 만들 때 `NamedEntryRegistry::subscribeEntry` 로 올리고, 사라지면 그 구독이 내린다. */
        static RegistrationList<const MaterialGraphNodeType>& getEntries();

        [[nodiscard]] const utf8*                   getName() const { return _pName; }
        [[nodiscard]] const utf8*                   getCategory() const { return _pCategory; }
        [[nodiscard]] MaterialGraphNodeRole         getRole() const { return _role; }
        [[nodiscard]] MaterialGraphNodeDomain       getDomain() const { return _domain; }
        [[nodiscard]] uint32                        getInputCount() const { return _inputCount; }
        [[nodiscard]] uint32                        getOutputCount() const { return _outputCount; }
        [[nodiscard]] uint32                        getSettingCount() const { return _settingCount; }
        [[nodiscard]] const MaterialGraphInputInfo& getInput( uint32 index ) const
        {
            SW_CHECK_INDEX( index, _inputCount );
            return _arrInput[index];
        }
        [[nodiscard]] const MaterialGraphOutputInfo& getOutput( uint32 index ) const
        {
            SW_CHECK_INDEX( index, _outputCount );
            return _arrOutput[index];
        }
        [[nodiscard]] const MaterialGraphSettingInfo& getSetting( uint32 index ) const
        {
            SW_CHECK_INDEX( index, _settingCount );
            return _arrSetting[index];
        }
        /** @brief 머티리얼 칸의 HLSL 형식입니다. 파라미터 노드가 아니면 빈 글입니다. */
        [[nodiscard]] string_view getParameterHLSLType() const { return _parameterHLSLType; }
        /** @brief 머티리얼 칸의 프로퍼티 형식입니다. 등록 글(`float4:Color`)의 뒤쪽을 `MaterialPacking::stringToType` 으로 읽은 값이고, 파라미터 노드가 아니면 `Unknown` 입니다. */
        [[nodiscard]] MaterialPropertyType getParameterPropertyType() const { return _parameterPropertyType; }
        /** @brief 식이 부르는 함수가 든 `.hlsli` 에셋 경로입니다. 없으면 빈 글입니다. */
        [[nodiscard]] string_view getIncludeFile() const { return _include; }
        /** @brief 이 종류를 선언한 팩 파일입니다. 엔진 등록이면 빈 글입니다. */
        [[nodiscard]] string_view getSourceFile() const { return _source; }
        /** @brief 입력 핀 번호입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findInputIndex( string_view name ) const;
        /** @brief 설정입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const MaterialGraphSettingInfo* findSetting( string_view name ) const;
        /** @brief 선언 글이 문법에 맞지 않으면 그 까닭입니다. 맞으면 nullptr 입니다(`MaterialGraphNodeRegistry::collectProblems`). */
        [[nodiscard]] const utf8* findProblem() const { return _pProblem; }

    private:
        const utf8*              _pName;
        const utf8*              _pCategory;
        const utf8*              _pProblem;
        string_view              _parameterHLSLType;
        string_view              _include;
        string_view              _source;
        MaterialPropertyType     _parameterPropertyType;
        MaterialGraphInputInfo   _arrInput[kMaxInput];
        MaterialGraphOutputInfo  _arrOutput[kMaxOutput];
        MaterialGraphSettingInfo _arrSetting[kMaxSetting];
        uint32                   _inputCount;
        uint32                   _outputCount;
        uint32                   _settingCount;
        MaterialGraphNodeRole    _role;
        MaterialGraphNodeDomain  _domain;
        Subscription             _registration; ///< 등록표에 오른 이 종류(거절이면 빈 구독). 맨 끝 멤버라 다른 칸보다 먼저 풀린다
    };

    /**
     * @brief 정점 단계에서 구해 픽셀로 넘기는 그래프 입력 하나(보간 칸)입니다. 생성 글이 `context._user.<_name>` 을 읽는 그래프만 그 칸을 연다.
     * @details 언리얼 머티리얼 컴파일러가 쓰인 입력만 보간 칸에 싣는 것과 같다. 새 정점 단계 입력은 `MaterialGraphNodeRegistry.cpp` 의 표 한 줄과 그 칸을 읽는 노드 한 줄(`MaterialGraphNodes.cpp`)이고, 셰이더는 고치지 않는다.
     *          PassCB 값(`g_ViewPosition` · `g_SourceTexel`)은 모든 패스에 걸려 있어 여는 칸이 없고 노드 식이 바로 읽는다.
     */
    struct MaterialGraphVaryingInfo
    {
        string_view _name;             ///< `MaterialVaryings` 칸 이름(`_objectPosition`)
        string_view _hlslType;         ///< 보간 한정자를 앞에 붙인 HLSL 형식(`nointerpolation float3`)
        string_view _vertexExpression; ///< 정점 문맥 `context`(VertexContext)로 값을 구하는 HLSL 식
    };

    /**
     * @struct MaterialGraphNodeRegistry
     * @brief 등록된 노드 종류의 표입니다.
     */
    struct MaterialGraphNodeRegistry : public NamedEntryRegistry<MaterialGraphNodeType>
    {
        /** @brief 사용자 보간 칸 시맨틱 TEXCOORD8 ~ TEXCOORD14 의 수입니다(material_shader.hlsli). 정점 단계 입력 표가 이보다 길면 빌드가 멈춘다. */
        static constexpr uint32 kMaxVarying           = 7;
        static constexpr uint32 kFirstVaryingSemantic = 8;
        /** @brief 정점 단계 입력 표입니다. 생성물은 표 차례로 칸을 싣는다. */
        [[nodiscard]] SW_DEV_TOOLS_API static span<const MaterialGraphVaryingInfo> getVaryingTable();
        /** @brief 등록 순서의 종류 목록을 @p outListType 에 담습니다(편집기 메뉴). */
        SW_DEV_TOOLS_API static void collectTypes( vector<const MaterialGraphNodeType*>& outListType );
        /** @brief 문법이 틀린 등록을 글로 @p outListProblem 에 더합니다(단위 테스트가 본다). */
        SW_DEV_TOOLS_API static void collectProblems( vector<string>& outListProblem );
        /** @brief 입력 핀 선언 한 줄(`Name:type`, `!` · `=기본`)을 읽습니다. 글 조각은 @p entry 를 가리킵니다. `Name:type` 꼴이 아니거나 형식을 모르면 false 입니다. */
        [[nodiscard]] SW_DEV_TOOLS_API static bool parseInputInfo( string_view entry, MaterialGraphInputInfo& outPin );
        /** @brief 형식 이름(`float3`)의 형식입니다. 모르면 `Invalid` 입니다. */
        [[nodiscard]] SW_DEV_TOOLS_API static MaterialGraphValueType parseValueType( string_view name );
        /** @brief float ~ float4 의 칸 수입니다. 실수 형식이 아니면 0 입니다. */
        [[nodiscard]] static constexpr uint32 getComponentCount( MaterialGraphValueType type ) { return type <= MaterialGraphValueType::Float4 ? static_cast<uint32>( type ) : 0; }
        /** @brief 형식의 HLSL 이름입니다(`float3`). */
        [[nodiscard]] SW_DEV_TOOLS_API static const utf8* getHLSLTypeName( MaterialGraphValueType type );
    };
} // namespace sw

/** @brief 머티리얼 칸이 되는 노드 하나를 등록합니다(파일 범위, `namespace sw` 안). @p parameter 는 `HLSL 형식:프로퍼티 형식` 이고, 칸이 아닌 조각 노드는 `SW_MATERIAL_GRAPH_NODE` 다. */
#define SW_MATERIAL_GRAPH_PARAMETER_NODE( name, category, inputs, outputs, settings, parameter )    \
    static const ::sw::MaterialGraphNodeType sw_materialGraphNode_##name                            \
    {                                                                                               \
        #name, category, inputs, outputs, settings, parameter, ::sw::MaterialGraphNodeRole::Snippet \
    }

/** @brief HLSL 조각 노드 하나를 등록합니다(파일 범위, `namespace sw` 안). 머티리얼 칸이 없는 `SW_MATERIAL_GRAPH_PARAMETER_NODE` 다. */
#define SW_MATERIAL_GRAPH_NODE( name, category, inputs, outputs, settings ) SW_MATERIAL_GRAPH_PARAMETER_NODE( name, category, inputs, outputs, settings, "" )

/** @brief 후처리 그래프에만 두는 화면 입력 노드 하나를 등록합니다(`MaterialGraphNodeDomain::PostProcess`, 메뉴 묶음 "Post Process"). 표면 그래프에 두면 컴파일이 거절한다. */
#define SW_MATERIAL_GRAPH_POST_PROCESS_NODE( name, inputs, outputs )                                                                             \
    static const ::sw::MaterialGraphNodeType sw_materialGraphNode_##name                                                                         \
    {                                                                                                                                            \
        #name, "Post Process", inputs, outputs, "", "", ::sw::MaterialGraphNodeRole::Snippet, "", "", ::sw::MaterialGraphNodeDomain::PostProcess \
    }
