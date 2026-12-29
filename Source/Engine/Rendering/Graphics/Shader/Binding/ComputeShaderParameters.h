/**
 * @file ComputeShaderParameters.h
 * @brief 컴퓨트 셰이더 매개변수 구조체 — 셰이더가 선언한 자원을 이름으로 적고, PSO 를 만들 때 이름 → 레지스터 표를 한 번 풀어 둡니다.
 * @details 패스 몸통은 레지스터 번호를 적지 않는다(`IRHIPassCommandList` 의 번호 걸기는 비공개다). 셰이더 형식 하나가 매개변수 칸(`ComputeShaderBuffer` 류)만 멤버로 둔
 *          구조체이고, PSO 생성이 리플렉션 레이아웃에서 그 칸들의 이름을 풀어 `ComputeShaderBindings` 로 PSO 옆에 둔다.
 *          기록은 칸에 값을 넣고(`parameters._instances = srv`) 풀어 둔 번호로 건다 — 기록 중 이름 찾기 · 맵 조회가 없다.
 *          셰이더가 선언했는데 구조체에 없는 자원은 PSO 를 만들 때 오류로 멈춘다(그 PSO 는 만들지 않는다). 구조체에 있는데 셰이더(이 변형)가 읽지 않는 이름은 걸지 않는다.
 *          언리얼 셰이더 매개변수 구조체(`BEGIN_SHADER_PARAMETER_STRUCT` + `FShaderParameterBindings`)와 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/StructRows.h"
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
    enum class ComputeShaderParameterType : uint8
    {
        ConstantBuffer, ///< `cbuffer` (b#)
        Buffer,         ///< `StructuredBuffer` · `ByteAddressBuffer` (t#)
        UAV,            ///< `RWStructuredBuffer` · `RWByteAddressBuffer` · `RWTexture2D` (u#)
        Count,          ///< 끝 표식(종류 수). 값으로 쓰지 않는다
    };

    /**
     * @struct ComputeShaderParameter
     * @brief 셰이더 매개변수 구조체의 칸 하나입니다 — 셰이더의 선언 이름(리플렉션 이름) · 종류와 이번 디스패치에 걸 번호.
     * @details 셰이더 형식은 이 칸(`ComputeShaderConstantBuffer` · `ComputeShaderBuffer` · `ComputeShaderUAV`)만 멤버로 둔 구조체다. 칸 선언 한 줄이 이름 · 종류 · 값 자리를 함께 내므로
     *          매개변수를 더할 때 고치는 곳은 그 한 줄이다(서수 열거와 이름 표를 따로 적지 않는다).
     */
    struct ComputeShaderParameter
    {
        const utf8*                _pName; ///< 셰이더의 선언 이름(리플렉션 이름)
        ComputeShaderParameterType _type;
        uint32                     _value; ///< 걸 디스크립터 번호(무효 번호는 걸지 않는다)
    };

    /** @brief 종류 @p TParameterType 의 칸입니다. 값은 그 종류의 번호 형식 @p TIndex 로만 채운다 — 읽기 칸에 UAV 번호를 넣는 코드는 컴파일되지 않는다. */
    template <ComputeShaderParameterType TParameterType, typename TIndex>
    struct ComputeShaderParameterOf : ComputeShaderParameter
    {
        constexpr explicit ComputeShaderParameterOf( const utf8* pName ) noexcept
            : ComputeShaderParameter{ pName, TParameterType, static_cast<uint32>( kInvalidDescriptorIndex ) }
        {
        }

        ComputeShaderParameterOf& operator=( TIndex value ) noexcept
        {
            _value = static_cast<uint32>( value );
            return *this;
        }
    };

    using ComputeShaderConstantBuffer = ComputeShaderParameterOf<ComputeShaderParameterType::ConstantBuffer, RHIBufferSRVIndex>;
    using ComputeShaderBuffer         = ComputeShaderParameterOf<ComputeShaderParameterType::Buffer, RHIBufferSRVIndex>;
    using ComputeShaderUAV            = ComputeShaderParameterOf<ComputeShaderParameterType::UAV, RHIUnorderedAccessIndex>;

    /** @brief 셰이더 형식 하나의 매개변수 칸들을 줄로 본 것입니다(소유하지 않는다). 칸이 없는 셰이더(루트 상수 · bindless 만 읽는다)는 빈 표입니다. */
    struct ComputeShaderParameterTable
    {
        const ComputeShaderParameter* _pParameter{ nullptr };
        uint32                        _count{ 0 };

        constexpr ComputeShaderParameterTable() = default;
        constexpr ComputeShaderParameterTable( const ComputeShaderParameter* pParameter, uint32 count )
            : _pParameter{ pParameter }
            , _count{ count }
        {
        }

        /** @brief 매개변수 구조체 @p shader 의 칸들을 선언 순서의 줄로 봅니다. 칸이 아닌 멤버를 섞은 구조체는 컴파일이 멈춘다(`StructRows`). */
        template <class TShader>
        [[nodiscard]] static ComputeShaderParameterTable of( const TShader& shader ) noexcept
        {
            const span<const ComputeShaderParameter> listParameter = StructRows<TShader, ComputeShaderParameter>::view( shader );
            return ComputeShaderParameterTable{ listParameter.data(), static_cast<uint32>( listParameter.size() ) };
        }

        /** @brief 셰이더 형식 @p TShader 의 선언(값을 채우지 않은 칸들)입니다. PSO 를 풀 때와 등록에 쓴다. 헤더의 상수라 DLL 마다 사본이 있다. */
        template <class TShader>
        [[nodiscard]] static ComputeShaderParameterTable ofType() noexcept
        {
            static const TShader s_declaration{};
            return of( s_declaration );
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
        static constexpr const utf8* kEntryType = "Compute shader";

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
     * @brief 컴퓨트 PSO 하나에서 풀어 둔 매개변수 서수 → 레지스터 표입니다. PSO 를 만들 때 `tryResolve` 가 한 번 채우고 PSO 옆에 둡니다.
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
        [[nodiscard]] static bool tryResolve( const ShaderBindingLayout& layout, const ComputeShaderParameterTable& table, string_view label, ComputeShaderBindings& outBindings );

    private:
        /**
         * @brief @p pso 를 걸고 풀어 둔 번호로 @p pValue(선언 순서의 칸, 무효 번호는 걸지 않는다)를 겁니다. 이 표가 @p declaration 으로 풀리지 않았으면 오류를 남기고 false 입니다.
         * @details 템플릿이 아닌 몸통이다 — 셰이더 형식마다 명령 면 헤더를 끌지 않는다.
         */
        [[nodiscard]] bool apply( IRHIPassCommandList& commands, RHIPipelineStateHandle pso, const ComputeShaderParameterTable& declaration, const ComputeShaderParameter* pValue ) const;

        /** @brief @p table 이 풀 때 쓴 표와 같은지입니다. 표는 헤더의 상수라 DLL 마다 사본이 있다 — 주소가 다르면 줄을 견준다. */
        bool isResolvedFor( const ComputeShaderParameterTable& table ) const;

        /** @brief 매개변수 종류 하나 — 받는 리플렉션 종류와 거는 명령입니다. 종류를 더하면 `getParameterTypeInfo` 의 표 한 줄입니다. */
        struct ParameterTypeInfo
        {
            void ( *_pBind )( IRHIPassCommandList& commands, uint32 value, uint8 slot );
            uint32 _bindingTypeMask; ///< 받는 `ShaderBindingType` 의 비트
        };
        static const ParameterTypeInfo& getParameterTypeInfo( ComputeShaderParameterType type );

    private:
        template <class TShader>
        friend class ComputeShaderParameters;

        const ComputeShaderParameter* _pParameter{ nullptr };
        uint32                        _count{ 0 };
        uint8                         _arrSlot[kMaxParameters]; ///< 선언 순서 → 레지스터(`kAbsentSlot` 은 걸지 않는다)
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
     * @brief 셰이더 형식 @p TShader 의 매개변수 값입니다 — 칸에 값을 넣고 `apply` 가 PSO 를 걸고 풀어 둔 번호로 겁니다.
     * @details @p TShader 는 매개변수 칸만 멤버로 둔 구조체다(GPUCullShader.h). 채우지 않은 칸은 걸지 않는다(셰이더가 그 칸을 읽지 않는 실행 · 자리표가 필요 없는 칸).
     */
    template <class TShader>
    class ComputeShaderParameters : public TShader
    {
    public:
        static_assert( StructRows<TShader, ComputeShaderParameter>::kCount <= ComputeShaderBindings::kMaxParameters,
                       "compute shader parameter struct is larger than ComputeShaderBindings::kMaxParameters" );

        /**
         * @brief @p pipeline 의 PSO 를 걸고 채운 매개변수를 겁니다(같은 PSO 를 다시 걸면 슬롯은 그대로다). PSO 가 이 셰이더 형식의 선언으로 풀리지 않았으면 오류로 걸지 않습니다.
         * @return 걸었으면 true — false 면 디스패치하지 않는다.
         */
        [[nodiscard]] bool apply( IRHIPassCommandList& commands, const ComputePipeline& pipeline ) const
        {
            const TShader& values = *this;
            return pipeline._bindings.apply( commands, pipeline._pso, ComputeShaderParameterTable::ofType<TShader>(), ComputeShaderParameterTable::of( values )._pParameter );
        }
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
                            ::sw::ComputeShaderParameterTable::ofType<::sw::ShaderType>() )
