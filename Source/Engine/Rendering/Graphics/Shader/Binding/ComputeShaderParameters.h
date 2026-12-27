/**
 * @file ComputeShaderParameters.h
 * @brief 컴퓨트 셰이더 매개변수 구조체 — 셰이더가 선언한 자원을 이름으로 적고, PSO 를 만들 때 이름 → 레지스터 표를 한 번 풀어 둡니다.
 * @details 패스 몸통은 레지스터 번호를 적지 않는다(`IRHIPassCommandList` 의 번호 걸기는 비공개다). 셰이더 형식 하나가 매개변수 서수(enum)와
 *          이름 · 종류 표(`kParameters`)를 두고, PSO 생성이 리플렉션 레이아웃에서 그 표를 풀어 `ComputeShaderBindings` 로 PSO 옆에 둔다.
 *          기록은 서수로 값을 채우고(`ComputeShaderParameters::set`) 풀어 둔 번호로 건다 — 기록 중 이름 찾기 · 맵 조회가 없다.
 *          셰이더가 선언했는데 표에 없는 자원은 PSO 를 만들 때 오류로 멈춘다(그 PSO 는 만들지 않는다). 표에 있는데 셰이더(이 변형)가 읽지 않는 이름은 걸지 않는다.
 *          언리얼 셰이더 매개변수 구조체(`BEGIN_SHADER_PARAMETER_STRUCT` + `FShaderParameterBindings`)와 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Base/RHIDescriptorIndex.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class IRHIPassCommandList;
    class ShaderBindingLayout;

    /** @brief 매개변수 하나의 종류입니다 — 거는 명령과 리플렉션 종류가 갈린다. */
    ENUM()
    enum class ComputeShaderParameterKind : uint8
    {
        ConstantBuffer, ///< `cbuffer` (b#)
        Buffer,         ///< `StructuredBuffer` · `ByteAddressBuffer` (t#)
        UAV,            ///< `RWStructuredBuffer` · `RWByteAddressBuffer` · `RWTexture2D` (u#)
    };

    /** @brief 셰이더 형식의 매개변수 표 한 줄입니다. 표는 그 형식의 `Parameter` 를 열쇠로 `EnumArray::makeKeyed` 가 짓는다(줄 순서가 어긋나면 컴파일이 멈춘다). */
    struct ComputeShaderParameterInfo
    {
        const utf8*                _pName; ///< 셰이더의 선언 이름(리플렉션 이름)
        ComputeShaderParameterKind _kind;
    };

    /** @brief 셰이더 형식 하나의 매개변수 표입니다(그 형식의 `kParameters`). 표가 없는 셰이더(루트 상수 · bindless 만 읽는다)는 빈 표입니다. */
    struct ComputeShaderParameterTable
    {
        const ComputeShaderParameterInfo* _pInfo{ nullptr };
        uint32                            _count{ 0 };

        constexpr ComputeShaderParameterTable() = default;
        constexpr ComputeShaderParameterTable( const ComputeShaderParameterInfo* pInfo, uint32 count )
            : _pInfo{ pInfo }
            , _count{ count }
        {
        }
        template <typename E>
        constexpr ComputeShaderParameterTable( const EnumArray<E, ComputeShaderParameterInfo>& infos ) // NOLINT(misc-explicit-constructor) — 셰이더 형식의 `kParameters` 를 표 인자에 그대로 넘긴다(`span` 이 배열을 받는 것과 같은 보기 변환)
            : _pInfo{ infos.data() }
            , _count{ static_cast<uint32>( infos.size() ) }
        {
        }
    };

    /**
     * @struct ComputeShaderRegistration
     * @brief 엔진 컴퓨트 셰이더 형식 하나의 등록 줄입니다(형식 이름 → 매개변수 표). 패스 종류 표(XML)의 줄이 형식 이름(`_computeShader`)으로 가리키고 표 로드가 이 등록부에서 푼다.
     * @details 형식을 정의한 헤더의 짝 .cpp 가 `SW_COMPUTE_SHADER( 형식 )` 한 줄로 올린다(GPUCullShader.cpp). 이름은 형식 이름 그대로라 따로 적는 글이 없다.
     *          언리얼 `IMPLEMENT_GLOBAL_SHADER` 가 셰이더 형식을 이름으로 전역 표에 올리는 자리다(기억에 의존한 비교).
     */
    struct SW_API ComputeShaderRegistration
    {
        static constexpr const utf8* kEntryKind = "Compute shader";

        const utf8*                 _pName{ nullptr };
        ComputeShaderParameterTable _parameters;

        const utf8* getEntryName() const { return _pName; }
        /** @brief 등록 목록입니다(등록 순서). 정적 초기화와 패스 종류 표 로드(게임 스레드)에서만 만진다. */
        static RegistrationList<const ComputeShaderRegistration>& getEntries();
    };

    /** @brief `SW_COMPUTE_SHADER` 가 두는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( ComputeShaderAutoRegister, ComputeShaderRegistration );

    /**
     * @class ComputeShaderBindings
     * @brief 컴퓨트 PSO 하나에서 풀어 둔 매개변수 서수 → 레지스터 표입니다. PSO 를 만들 때 `resolve` 가 한 번 채우고 PSO 옆에 둡니다.
     * @details 패스 명령 면의 번호 걸기(`bindCompute*`)를 부를 수 있는 유일한 자리다(`IRHIPassCommandList` 의 벗).
     */
    class SW_API ComputeShaderBindings
    {
    public:
        static constexpr uint32 kMaxParameters = 12;
        static constexpr uint8  kAbsentSlot    = 0xFF; ///< 이 변형의 셰이더가 읽지 않는 매개변수

        ComputeShaderBindings();

        /**
         * @brief @p layout(컴퓨트 PSO 의 리플렉션)에서 @p table 의 이름을 풀어 @p outBindings 를 채웁니다.
         * @details 셰이더가 선언한 버퍼 · 상수 버퍼 · RW 자원(space 0, 배열이 아닌 것, 루트 상수 블록 밖)이 표에 없거나 종류가 다르면 오류를 남기고 false 다 —
         *          부르는 쪽은 그 PSO 를 쓰지 않는다(걸지 않은 칸을 셰이더가 읽는 모양을 만들 수 없다).
         * @param label 오류에 남길 셰이더 경로입니다.
         */
        [[nodiscard]] static bool resolve( const ShaderBindingLayout& layout, const ComputeShaderParameterTable& table, string_view label, ComputeShaderBindings& outBindings );

    private:
        /**
         * @brief @p pso 를 걸고 풀어 둔 번호로 @p pValues(서수 순, 무효 번호는 걸지 않는다)를 겁니다. 이 표가 @p table 로 풀리지 않았으면 오류를 남기고 false 입니다.
         * @details 템플릿이 아닌 몸통이다 — 셰이더 형식마다 명령 면 헤더를 끌지 않는다.
         */
        [[nodiscard]] bool apply( IRHIPassCommandList& commands, RHIPipelineStateHandle pso, const ComputeShaderParameterTable& table, const uint32* pValues ) const;

        /** @brief @p table 이 풀 때 쓴 표와 같은지입니다. 표는 헤더의 상수라 DLL 마다 사본이 있다 — 주소가 다르면 줄을 견준다. */
        bool isResolvedFor( const ComputeShaderParameterTable& table ) const;

    private:
        template <class TShader>
        friend class ComputeShaderParameters;

        const ComputeShaderParameterInfo* _pInfo{ nullptr };
        uint32                            _count{ 0 };
        uint8                             _slots[kMaxParameters]; ///< 서수 → 레지스터(`kAbsentSlot` 은 걸지 않는다)
    };

    /**
     * @struct ComputePipeline
     * @brief 컴퓨트 PSO 핸들과 그 PSO 에서 풀어 둔 매개변수 표입니다(소유하지 않는 값). PSO 저장소가 내준다.
     */
    struct ComputePipeline
    {
        RHIPipelineStateHandle _pso{ 0 };
        ComputeShaderBindings  _bindings{};

        bool isValid() const { return _pso != nullptr; }
    };

    /**
     * @class ComputeShaderParameters
     * @brief 셰이더 형식 @p TShader 의 매개변수 값입니다 — 서수로 채우고 `apply` 가 PSO 를 걸고 풀어 둔 번호로 겁니다.
     * @details @p TShader 는 `enum Parameter : uint8 { …, Count }` 와 `static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( … )` 를 둔다.
     *          채우지 않은 서수는 걸지 않는다(셰이더가 그 칸을 읽지 않는 실행 · 자리표가 필요 없는 칸).
     */
    template <class TShader>
    class ComputeShaderParameters
    {
    public:
        using Parameter = typename TShader::Parameter;
        static_assert( TShader::Count <= ComputeShaderBindings::kMaxParameters, "compute shader parameter table is larger than ComputeShaderBindings::kMaxParameters" );

        ComputeShaderParameters()
        {
            for ( uint32& value : _valueArray )
            {
                value = static_cast<uint32>( kInvalidDescriptorIndex );
            }
        }

        /** @brief 상수 버퍼 · 읽기 버퍼 매개변수를 채웁니다. */
        void set( Parameter parameter, RHIBufferSRVIndex value )
        {
            SW_ASSERT( TShader::kParameters[parameter]._kind != ComputeShaderParameterKind::UAV );
            _valueArray[parameter] = static_cast<uint32>( value );
        }
        /** @brief 쓰기(UAV) 매개변수를 채웁니다. */
        void set( Parameter parameter, RHIUnorderedAccessIndex value )
        {
            SW_ASSERT( TShader::kParameters[parameter]._kind == ComputeShaderParameterKind::UAV );
            _valueArray[parameter] = static_cast<uint32>( value );
        }

        /**
         * @brief @p pipeline 의 PSO 를 걸고 채운 매개변수를 겁니다(같은 PSO 를 다시 걸면 슬롯은 그대로다). PSO 가 이 셰이더 형식의 표로 풀리지 않았으면 오류로 걸지 않습니다.
         * @return 걸었으면 true — false 면 디스패치하지 않는다.
         */
        [[nodiscard]] bool apply( IRHIPassCommandList& commands, const ComputePipeline& pipeline ) const
        {
            return pipeline._bindings.apply( commands, pipeline._pso, TShader::kParameters, _valueArray );
        }

    private:
        uint32 _valueArray[TShader::Count]{}; ///< 서수 순 값(무효 번호는 걸지 않는다)
    };
} // namespace sw

/**
 * @brief 엔진 컴퓨트 셰이더 형식 @p ShaderType 을 이름(형식 이름 그대로)으로 등록합니다(형식 헤더의 짝 .cpp, 파일 범위). 패스 종류 표의 `_computeShader` 가 이 이름을 적는다.
 * @code
 *     SW_COMPUTE_SHADER( GPUCullShader );
 * @endcode
 */
#define SW_COMPUTE_SHADER( ShaderType )                                                                                               \
    SW_STATIC_REGISTRATION( computeShader, ::sw::ComputeShaderRegistration, ::sw::ComputeShaderAutoRegister, ShaderType, #ShaderType, \
                            ::sw::ComputeShaderParameterTable{ ::sw::ShaderType::kParameters } )
