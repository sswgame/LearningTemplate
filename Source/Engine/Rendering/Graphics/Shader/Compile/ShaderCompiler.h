/**
 * @file ShaderCompiler.h
 * @brief DXC 와 D3DCompiler 로 HLSL 을 여러 백엔드용으로 컴파일하는 셰이더 컴파일러 인터페이스입니다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/PassKey.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/span.h"
#include "Core/Math/BitUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceResolver.h"
#include "Engine/System/Config/RHIBackend.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @enum ShaderStage
     * @brief 셰이더 파이프라인 스테이지 종류입니다(배열 인덱싱과 컴파일 단위).
     */
    ENUM()
    enum class ShaderStage : uint8
    {
        Vertex,   ///< 버텍스 셰이더 (VS)
        Pixel,    ///< 픽셀/프래그먼트 셰이더 (PS/FS)
        Compute,  ///< 컴퓨트 셰이더 (CS)
        Geometry, ///< 지오메트리 셰이더 (GS)
        Hull,     ///< 헐/테셀레이션 제어 셰이더 (HS/TCS)
        Domain,   ///< 도메인/테셀레이션 평가 셰이더 (DS/TES)
        Count,    // 메시 · 앰플리피케이션 단계는 메시 셰이더 PSO 를 들일 때 표와 함께 더한다
    };

    /**
     * @enum ShaderStageFlag
     * @brief 리소스 바인딩 가시성과 파이프라인 스테이지 조합용 비트 플래그입니다.
     */
    ENUM( Flags )
    enum class ShaderStageFlag : uint8
    {
        None     = 0,
        Vertex   = BitUtil::bit( 0 ),
        Pixel    = BitUtil::bit( 1 ),
        Compute  = BitUtil::bit( 2 ),
        Geometry = BitUtil::bit( 3 ),
        Hull     = BitUtil::bit( 4 ),
        Domain   = BitUtil::bit( 5 ),

        AllGraphics = Vertex | Pixel | Geometry | Hull | Domain,
        All         = AllGraphics | Compute,
    };

    /**
     * @struct ShaderStageInfo
     * @brief 스테이지 하나의 테이블 항목입니다. 축약 태그, 기본 진입점, 컴파일 프로파일(SM5 / SM6)을 담습니다.
     * @details 쿠커의 태그와 기본 진입점, 컴파일러의 프로파일, 바인딩 레이아웃의 비트 변환이 모두 이 테이블을 본다(switch 를
     *          파일마다 두지 않는다). 스테이지를 추가하려면 열거형과 이 테이블에 한 줄씩 더한다. `_pProfileSm5` 가 nullptr 이면
     *          SM5(DXBC, D3D11)에 그 스테이지가 없다는 뜻이다.
     */
    struct ShaderStageInfo
    {
        const utf8* _pTag;        ///< 파일 이름과 로그에 쓰는 축약("vs")
        const utf8* _pEntryPoint; ///< 기본 진입점("VSMain")
        const utf8* _pProfileSm5; ///< DXBC(D3D11) 프로파일("vs_5_0"). 없으면 nullptr
        const utf8* _pProfileSm6; ///< DXIL과 SPIR-V 프로파일("vs_6_6")
        const utf8* _pStageMacro; ///< 컴파일러가 이 단계 컴파일에 넣는 매크로("SW_SHADER_STAGE_VERTEX") — 셰이더가 단계마다 갈리는 길을 한 곳에서 고른다(머티리얼 샘플의 밉 바이어스)

        /** @brief 스테이지의 테이블 항목입니다. `Count` 이상이면 버텍스 항목을 반환합니다(폴백). */
        [[nodiscard]] static const ShaderStageInfo& find( ShaderStage stage ) noexcept;

        /** @brief 스테이지의 가시성 비트입니다. `Count` 이상이면 `None` 입니다. */
        [[nodiscard]] static constexpr ShaderStageFlag toFlag( ShaderStage stage ) noexcept
        {
            return ( stage < ShaderStage::Count ) ? static_cast<ShaderStageFlag>( EnumUtil::bit<uint8>( stage ) ) : ShaderStageFlag::None;
        }

        /** @brief @p entryPoint 가 비어 있으면 스테이지의 기본 진입점(테이블의 `_pEntryPoint`)을 반환합니다. 진입점 기본값은 이 테이블 하나가 정합니다. */
        [[nodiscard]] static string_view resolveEntryPoint( const string_view entryPoint, const ShaderStage stage ) noexcept
        {
            return entryPoint.empty() ? string_view( find( stage )._pEntryPoint ) : entryPoint;
        }
    };

    inline const ShaderStageInfo& ShaderStageInfo::find( ShaderStage stage ) noexcept
    {
        static constexpr auto kArrInfo = EnumArray<ShaderStage, ShaderStageInfo>::makeKeyed( {
            {  ShaderStage::Vertex,   { "vs", "VSMain", "vs_5_0", "vs_6_6", "SW_SHADER_STAGE_VERTEX" }},
            // Vertex
            {   ShaderStage::Pixel,    { "ps", "PSMain", "ps_5_0", "ps_6_6", "SW_SHADER_STAGE_PIXEL" }},
            // Pixel
            { ShaderStage::Compute,  { "cs", "CSMain", "cs_5_0", "cs_6_6", "SW_SHADER_STAGE_COMPUTE" }},
            // Compute
            {ShaderStage::Geometry, { "gs", "GSMain", "gs_5_0", "gs_6_6", "SW_SHADER_STAGE_GEOMETRY" }},
            // Geometry
            {    ShaderStage::Hull,     { "hs", "HSMain", "hs_5_0", "hs_6_6", "SW_SHADER_STAGE_HULL" }},
            // Hull
            {  ShaderStage::Domain,   { "ds", "DSMain", "ds_5_0", "ds_6_6", "SW_SHADER_STAGE_DOMAIN" }},
            // Domain
        } );
        return kArrInfo[( stage < ShaderStage::Count ) ? stage : ShaderStage::Vertex];
    }

    /** @brief 그 형식을 내는 컴파일러입니다. */
    ENUM()
    enum class ShaderCompilerTool : uint8
    {
        Fxc, ///< d3dcompiler(SM5 프로파일, Windows 전용)
        Dxc, ///< dxc(SM6 프로파일)
    };

    /**
     * @brief 백엔드 하나가 읽는 셰이더 바이트코드의 공통 사실입니다. DXC 인자 · 후처리는 컴파일러 백엔드의 표(`ShaderCompilerBackendInternal::getDxcTargetRow`, ShaderBackendRunResult.cpp)가 같은 순서로 든다.
     * @details 컴파일 대상은 백엔드 그대로다(`RHIBackend`) — 백엔드마다 바이트코드가 하나라 대상 형식 열거를 따로 두지 않는다. 한 백엔드가 여러 형식을 읽게 되면(언리얼 `EShaderPlatform`) 그때 나눈다.
     */
    struct ShaderTargetFormatInfo
    {
        ShaderCompilerTool _tool;
        const utf8*        _pExtension; ///< 쿠킹 바이너리 확장자. SPIR-V 둘은 같아야 한다
        uint8              _bSPIRV : 1; ///< 리플렉션 · 바인딩 검사가 SPIR-V 를 읽는다(WGSL 꾸러미는 안의 SPIR-V 를 꺼내 읽는다 — `WebGPUShaderContainer::findSPIRV`)
        /// 웨이브 연산이 없는 형식이다. 컴파일러가 `SW_NO_WAVE_OPS=1` 을 늘 넣고, 요청 define 의 같은 이름은 뺀다(`ShaderBackendParams::makeRequestDefines`). SM5.0 · WebGPU 의 subgroups(선택 기능)
        uint8 _bNoWaveOperations : 1;
    };

    /** @brief 형식 표입니다. 새 대상(WebGPU 의 SPIR-V → WGSL)은 여기와 컴파일러 표에 한 줄씩이다(언리얼 `IShaderFormat` 자리, 기억). 행 타입 안에는 자기 타입의 constexpr 배열을 둘 수 없어 표 타입이 따로다. */
    struct ShaderTargetFormatTable
    {
        static constexpr auto kArrRow = EnumArray<RHIBackend, ShaderTargetFormatInfo>::makeKeyed( {
            {RHIBackend::DirectX11, { ShaderCompilerTool::Fxc, ".dxbc", 0, 1 }}, // DXBC(d3dcompiler)
            {RHIBackend::DirectX12, { ShaderCompilerTool::Dxc, ".dxil", 0, 0 }}, // DXIL
            {   RHIBackend::Vulkan,  { ShaderCompilerTool::Dxc, ".spv", 1, 0 }}, // Vulkan 1.2 SPIR-V(dxc -spirv)
            {   RHIBackend::OpenGL,  { ShaderCompilerTool::Dxc, ".spv", 1, 0 }}, // OpenGL SPIR-V(dxc -spirv)
            {   RHIBackend::WebGPU, { ShaderCompilerTool::Dxc, ".wgsl", 1, 1 }}, // WGSL — dxc -spirv 의 SPIR-V 를 Tint 가 옮기고 둘을 한 꾸러미에 담는다(`WebGPUShaderContainer`)
        } );

        /** @brief 백엔드의 행입니다. `Count` 이상이면 nullptr 입니다. */
        static constexpr const ShaderTargetFormatInfo* find( RHIBackend backend ) noexcept
        {
            return backend < RHIBackend::Count ? &kArrRow[backend] : nullptr;
        }
    };

    /**
     * @struct ShaderMacroDefine
     * @brief 셰이더 전처리 매크로 정의입니다(NAME=VALUE).
     */
    struct ShaderMacroDefine
    {
        string _name;
        string _value;

        /**
         * @brief `"NAME=VALUE"` · `"NAME"` · `"NAME="` 한 줄을 매크로로 해석합니다. 값이 없거나 비면 1 입니다.
         * @details PSO 생성 경로(DX11, DX12, GL)와 바인딩 레이아웃 캐시가 같은 문자열 형식을 쓰므로 파싱은 여기 하나다. 캐시 키(`ShaderCooker::makeCanonicalDefines`)는
         *          컴파일러에 넘기는 이름 · 값을 그대로 적으므로, 빈 값을 여기서 1 로 맞춰야 `FOO` · `FOO=` · `FOO=1` 이 같은 바이트코드 · 같은 키가 된다.
         */
        static ShaderMacroDefine parse( string_view define )
        {
            string_view name  = StringUtil::trim( define );
            string_view value = "1";
            (void)StringUtil::trySplitKeyValue( define, name, value );
            return ShaderMacroDefine{ string( name ), string( value.empty() ? string_view( "1" ) : value ) };
        }

        /** @brief 글 목록(`string` · `string_view`)의 @p firstIndex 부터를 `parse` 로 풀어 @p outListDefine 뒤에 더합니다. 빈 글은 건너뛴다. */
        template <typename TText>
        static void appendParsed( const vector<TText>& listText, vector<ShaderMacroDefine>& outListDefine, size_t firstIndex = 0 )
        {
            for ( size_t index = firstIndex; index < listText.size(); ++index )
            {
                if ( listText[index].empty() == false )
                    outListDefine.push_back( parse( listText[index] ) );
            }
        }

        /** @brief `NAME=VALUE` 한 글입니다. 캐시 키 · 요청 기록 · 로그가 같은 꼴로 적는다. */
        [[nodiscard]] string makeText() const
        {
            string text = _name;
            text += '=';
            text += _value;
            return text;
        }
    };

    /**
     * @struct ShaderEnginePolicy
     * @brief 엔진 설정 중 셰이더 컴파일에 들어가는 값의 사본입니다(`ShaderCompiler::appendEngineDefines` 가 define 으로 펼친다).
     * @details 설정은 다시 읽기가 제자리에서 덮고 그 울타리(`ConfigSubsystem::setWriteFence`)는 렌더 스레드만 기다린다 — 컴파일 워커가 `EngineConfig` 를 직접 읽으면 덮기와 겹친다.
     *          그래서 요청을 만드는 쪽(게임 · 렌더 스레드의 `ShaderCacheSubsystem`, 쿠킹 시작)이 `capture` 로 사본을 떠 요청에 실어 보낸다(언리얼이 셰이더 컴파일 환경을 잡에 값으로 싣는 것과 같다).
     */
    struct ShaderEnginePolicy
    {
        /** @brief 사본의 값 하나입니다. 매크로 이름과 읽는 설정 칸은 ShaderCompiler.cpp 의 정책 표 한 줄이다(`capture` · `appendEngineDefines` 가 같은 표를 돈다). */
        ENUM()
        enum class Value : uint8
        {
            TaaHistoryWeight,
            ProbeNormalBias,
            ProbeViewBias,
            ProbeBackfaceFloor,
            ProbeChebyshevExponent,
            TaaMinHistoryWeight,
            TaaVarianceClipGamma,
            TaaVelocityRejectPixels,
            AutoExposureLowPercent,
            AutoExposureHighPercent,
            AutoExposureHistogramLogMin,
            AutoExposureHistogramLogMax,
            Count,
        };

        EnumArray<Value, float32> _arrValue;

        /** @brief 엔진 설정에서 사본을 뜹니다. 설정 덮기와 겹치지 않는 스레드(게임 스레드 · 렌더 스레드)에서만 부른다. */
        [[nodiscard]] SW_API static ShaderEnginePolicy capture();
    };

    /**
     * @struct ShaderCompileDesc
     * @brief 셰이더 컴파일 요청 디스크립터입니다.
     */
    struct ShaderCompileDesc
    {
        ShaderSourceID            _source;                             ///< HLSL 소스의 에셋 경로(디스크 경로가 아니다 — 쿠커도 에셋 경로를 넣는다)
        string                    _entryPoint;                         ///< 진입점 함수 이름(예: "VSMain", "CSMain")
        vector<ShaderMacroDefine> _listDefine;                         ///< 추가 전처리 매크로(-D NAME=VALUE)
        ShaderStage               _stage        = ShaderStage::Vertex; ///< 컴파일 대상 셰이더 스테이지
        RHIBackend                _targetFormat = RHIBackend::Vulkan;  ///< 출력 포맷
        /**
         * @brief 디버그 정보를 넣고 최적화를 끄는(`-Zi -Od` / `D3DCOMPILE_DEBUG|SKIP_OPTIMIZATION`) 컴파일인지 나타냅니다.
         * @details 요청하는 쪽이 정한다. 주의: 빌드 구성(SW_DEBUG)이 정하면 쿠킹된 바이너리(저장소에 커밋되고 배포에
         *          실리는 것)의 내용이 "어느 App.exe 가 쿠커로 돌았나" 에 따라 달라지고, 쿠커가 Debug 를 먼저 집으면
         *          커밋된 셰이더가 모두 무최적화가 된다. 런타임
         *          라이브 컴파일(ShaderCacheSubsystem)은 Debug 에서 켜고, 쿠커는 절대 켜지 않는다.
         */
        uint8 _bDebugCodegen = SW_FALSE;
        /**
         * @brief 이 컴파일에 들어가는 엔진 설정 값의 사본입니다(`ShaderEnginePolicy`). 컴파일(`ShaderCompiler::compileHLSL`)은 이것이 없으면 오류로 진다 — 워커가 설정을 직접 읽어 채우지 않는다.
         * @details `ShaderCacheSubsystem` 는 요청을 받을 때 자기 사본을 싣는다(요청이 실어 온 값은 덮는다). 캐시를 거치지 않는 쪽(쿠커 · 재컴파일기)은 쿠킹 시작에 뜬 사본을 싣는다. 메모리 캐시 키에는 넣지 않는다(지문이 섞는다).
         */
        optional<ShaderEnginePolicy> _enginePolicy;
    };

    /**
     * @struct ShaderCompileResult
     * @brief 셰이더 컴파일 결과입니다.
     */
    struct ShaderCompileResult
    {
        vector<uint8> _bytecode;     ///< 컴파일된 바이트코드
        string        _errorMessage; ///< 실패했을 때의 컴파일러 오류 메시지
        /**
         * @brief 이 바이트코드의 쿠킹 기록입니다 — 작업(`CookJob`)이 기록한 입력(주 소스 · 연 헤더 · 찾아봤지만 없던 앞자리 후보)과 그 키, 바이트코드 해시.
         * @details "이 바이트코드가 지금도 맞는가" 는 이 기록 하나로 본다(`CookRecord::isFresh`) — 셰이더 DDC · 메모리 캐시 · 쿠킹본 판정이 같은 답을 낸다.
         *          어느 헤더를 열었는지는 바이트코드의 리플렉션에 없어 include 처리기가 소스를 읽는 순간 작업에 적는다. 없던 후보도 입력이다 — 거기에 같은 이름의 헤더가 생기면
         *          다음 컴파일은 그것을 연다(가림). 쿠킹본에서 온 결과에는 입력이 없다. 실패한 결과는 진 자리까지 읽은 입력과 그 키를 담고 바이트코드 해시는 0 이다.
         *          데우기가 이 키를 기록 때의 키와 견줘 의존 입력이 바뀌었는지 본다(`ShaderRequestLog::isStale`). 입력을 풀기 전에 진 결과는 비어 있다.
         */
        CookRecord _record;
        bool       _bSuccess{ false };  ///< 컴파일 성공 여부
        bool       _bNotBaked{ false }; ///< 구워 둔 것이 없어 진 결과다(컴파일러를 부르지 않았다 — `ShaderCompiler::loadCompiled`)
    };

    /** @struct ShaderAllowedWarning @brief 컴파일이 받아 주는 경고 하나입니다. */
    REFLECT()
    struct SW_API ShaderAllowedWarning
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _pattern; ///< 경고 줄에 이 글이 들면 받아 준다(DXC 는 `[-W이름]`, FXC 는 `X3206` 같은 번호)
        PROPERTY( Required )
        string _reason; ///< 받아 주는 까닭
    };

    /**
     * @struct ShaderWarningPolicy
     * @brief 성공한 컴파일의 경고를 가르는 목록입니다(`Config/Dev/DevConfig.json:_shaderWarning`). 목록 밖 경고는 컴파일 실패다.
     * @details 실행 중 컴파일과 쿠킹이 같은 DDC 를 쓴다. 실행 중에 경고를 지나 캐시에 든 바이트코드는 쿠킹이 캐시로 받아 경고를 다시 못 보므로, 실패로 가르는 자리는 컴파일 한 곳이다.
     *          언리얼은 셰이더마다 `CFLAG_WarningsAsErrors` 를 켤 수 있다. 이 엔진은 모두 켜고 받아 줄 것만 목록에 둔다(린트 기준선과 같은 꼴).
     */
    REFLECT()
    struct SW_API ShaderWarningPolicy
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<ShaderWarningPolicy> kConfigFile{ kDevConfigFile, DevConfigSection::kShaderWarning };

        PROPERTY( Required )
        vector<ShaderAllowedWarning> _listAllowed;

        /** @brief 컴파일러가 낸 글 @p compilerText 에서 목록 밖 경고 줄만 모아 돌려줍니다. 경고가 아닌 줄(코드 · 화살표 · note)은 보지 않는다. */
        [[nodiscard]] string findDisallowedWarnings( string_view compilerText ) const;
        /** @brief 목록의 글을 섞은 해시입니다. 도구 지문에 들어 목록을 바꾸면 옛 컴파일 기록이 낡는다. */
        [[nodiscard]] uint64 computeHash() const;
        /** @brief 빈 글 · 빈 까닭을 오류로 봅니다(`ConfigSubsystem::readConfig` 가 부른다). */
        void validate( ValidationContext& context ) const;
    };

    struct ShaderMessageText;

    class ShaderCompileClaims;
    class ShaderCompileSession;

    /** @brief 묶음 컴파일이 컴파일 기록을 두는 단위입니다. */
    ENUM()
    enum class ShaderRecordScope : uint8
    {
        Request, ///< 요청마다 파일 하나 — 뒤이은 실행 중 컴파일이 요청 하나로 찾는다(데우기 · 핫 리로드)
        Source,  ///< 소스 · 형식마다 파일 하나(`ShaderSourceRecord`) — 쿠킹이 같은 묶음으로 다시 온다
    };

    /**
     * @class ShaderCompileKey
     * @brief 셰이더를 컴파일해도 된다는 증표입니다. 컴파일하는 함수는 모두 이것을 받는다 — 없는 쪽은 `ShaderCompiler::loadCompiled`(구운 것만)밖에 부르지 못한다.
     * @details 실행 중 캐시 미스가 조용히 컴파일로 이어지지 않게 한다(사용자 결정 2026-12-27). 컴파일하는 자리는 아래 친구뿐이다: 명시한 굽기(`ShaderRequestLog` · 쿠커)와
     *          사용자가 에디터에서 고친 셰이더(`ShaderCacheSubsystem::findEditCompileKey`). 언리얼 쿠킹 빌드가 컴파일러 없이 라이브러리만 읽는 것을 개발 실행에도 건다.
     */
    class ShaderCompileKey final : public PassKey
    {
    private:
        friend class ShaderCacheSubsystem;            // 에디터에서 고친 셰이더
        friend class ShaderRequestLog;                // 요청 기록 굽기(`--cook-shaders -shader-request-dir`)
        friend class PassKeyAccess<ShaderCompileKey>; // 쿠커 · 컴파일을 보는 단위 테스트

        explicit ShaderCompileKey() = default;
    };

    /** @brief 묶음 컴파일의 결과 하나를 부른 쪽 값 하나로 바꿉니다 — 요청 번호(목록의 자리)와 결과를 받는다(`ShaderCompiler::compileBatch`). */
    template <typename TValue>
    using ShaderCompileTransform = Delegate<TValue( uint32 requestIndex, const ShaderCompileResult& result )>;

    /**
     * @class ShaderCompiler
     * @brief HLSL 소스를 RHI 백엔드별 바이트코드(DXIL, SPIR-V, DXBC)로 컴파일하는 파사드입니다.
     */
    class SW_API ShaderCompiler
    {
    public:
        /**
         * @brief 구워 둔 바이트코드를 셰이더 DDC 에서 읽습니다. 컴파일도 전처리도 하지 않습니다. 없거나 낡았으면 `_bNotBaked` 인 실패이고 오류 글이 굽는 방법을 적습니다.
         * @details 요청마다의 기록(실행 중 읽기 · 데우기가 쓴 것)을 먼저 보고, 없으면 소스마다의 기록(쿠킹이 쓴 것)을 본 뒤 요청 기록으로 적어 둔다 — 다음 실행은 큰 소스 기록을 읽지 않는다.
         * @param session 한동안 같은 파일을 보는 요청들의 표(공급자가 든다)
         */
        [[nodiscard]] static ShaderCompileResult loadCompiled( const ShaderCompileDesc& desc, ShaderCompileSession& session );
        /**
         * @brief HLSL 셰이더를 컴파일합니다. 셰이더 DDC(`DerivedDataCache` 의 `Shader` 버킷 — 구성이 함께 쓰는 셰이더 디스크 캐시는 이것 하나다)에 맞으면 컴파일하지 않습니다.
         * @param desc 컴파일 디스크립터. `_enginePolicy` 가 없으면 컴파일하지 않고 실패를 돌려준다(엔진 설정을 이 스레드에서 읽지 않는다).
         * @return 컴파일 결과(성공 여부와 바이트코드)
         * @details 스레드 계약: 워커에서 동시에 불린다(병렬 쿠킹). 공유 상태는 읽기 전용(`AssetPaths` 읽기)이거나 원자값이다.
         *          서로 다른 @p desc 만 동시에 넣는다 — 같은 셰이더 변형을 두 스레드가 동시에 컴파일하면 같은 캐시 파일을 함께 쓴다.
         * @param pClaims 지금 컴파일하는 글의 표(실행 중 컴파일). 글이 같은 요청이 동시에 오면 한 스레드만 컴파일한다. nullptr 이면 기다리지 않는다
         * @param pSession 한동안 같은 파일을 보는 요청들의 표(실행 중 컴파일 공급자가 든다). 있으면 DDC 적중을 그 표로 먼저 보고(소스 풀기 · 입력 해시를 요청마다 되풀이하지 않는다),
         *        빗나가면 표 없이 디스크를 새로 보고 컴파일한다. nullptr 이면 늘 디스크를 본다
         */
        static ShaderCompileResult compileHLSL( const ShaderCompileKey& key, const ShaderCompileDesc& desc, ShaderCompileClaims* pClaims = nullptr, ShaderCompileSession* pSession = nullptr );
        /**
         * @brief 요청 묶음을 병렬로 컴파일하고 결과를 요청 차례대로 돌려줍니다(핫 리로드 · 테스트).
         * @details 요청마다 DDC 를 보고, 없는 것만 한 번 전처리해 닿는 글이 서로 다른 것만 하나씩 컴파일한다 — 글이 같은 변형은 그 결과를 함께 받는다(지면 같은 오류를 받는다).
         *          같은 글 가운데 목록에서 가장 앞선 요청이 컴파일하므로 워커 수와 무관하게 같은 바이트다. 소스는 묶음 동안 한 번만 읽는다(`ShaderCompileSession`).
         *          결과 칸은 이 함수가 쥐고 요청마다 한 번 채운다 — 부르는 쪽이 워커에서 컨테이너를 만지는 길이 없다.
         *          언리얼 `FShaderCompilingManager` 의 작업 묶음 · 중복 작업 합치기(`FShaderJobCache`) 자리다.
         * @param recordScope 기록을 요청마다 쓸지 소스마다 한 번 쓸지
         */
        [[nodiscard]] static vector<ShaderCompileResult> compileBatch( const ShaderCompileKey& key, const vector<ShaderCompileDesc>& listDesc, ShaderRecordScope recordScope );

        /**
         * @brief 위와 같이 컴파일하되 결과마다 @p transform 이 돌려준 값만 요청 차례의 칸에 남깁니다 — 바이트코드를 모두 쥐지 않고 결과마다 일을 하는 묶음(쿠킹 · 데우기)이 쓴다.
         * @details @p transform 은 워커에서 동시에 불린다(요청 번호 순서가 아니다). 그 반환값을 이 함수가 그 요청의 칸에 둔다 — 콜백은 출력 칸을 받지 않는다.
         *          쿠킹 묶음은 변형이 만 단위라(엔진 DX12 약 2 만) 결과를 모두 모으면 바이트코드가 묶음 끝까지 메모리에 남는다.
         */
        template <typename TValue>
        [[nodiscard]] static vector<TValue> compileBatch( const ShaderCompileKey& key, const vector<ShaderCompileDesc>& listDesc, ShaderRecordScope recordScope, const ShaderCompileTransform<TValue>& transform );

        /**
         * @brief 엔진이 모든 컴파일에 넣는 define(구조 버퍼 번호 칸 `SW_ENGINE_BUFFER_INDEX_<선언 이름>=<선언 이름>Index`, 머티리얼 채움 칸 앞말 `SW_MATERIAL_PADDING_FIELD`, 렌더 정책 `SW_TAA_*` · `SW_PROBE_*` · `SW_AUTO_EXPOSURE_*`)을 @p inoutList 뒤에 더합니다.
         * @details 렌더 정책 값은 `EngineConfig::_render`(Config/Engine/EngineConfig.json)가 정본이다 — 셰이더가 읽는 정책 값은 이 한 경로로만 간다(셰이더에 기본값이 없다).
         *          값은 요청이 실어 온 사본 @p enginePolicy 다 — 컴파일 워커에서 불리므로 설정을 직접 읽지 않는다.
         * @details 요청에 없고 엔진 바이너리가 정하는 컴파일 입력이라 작업 키의 설정 해시(동작의 define 목록)에 이 목록이 든다 —
         *          그래야 표가 바뀌면 모든 셰이더 캐시(실행 캐시 · 컴파일 기록 · 쿠킹본)가 함께 낡는다. 요청 desc 로 키를 만드는 캐시가 이 값을 몰라
         *          옛 칸 번호의 바이트를 새것으로 돌려준 결함(DX11 · GL 검정 화면)이 있었다.
         */
        static void appendEngineDefines( vector<ShaderMacroDefine>& inoutList, const ShaderEnginePolicy& enginePolicy );
        /**
         * @brief 목표 형식 @p targetFormat 이 정하는 define(단계 바인딩 한도 `SW_STAGE_TEXTURE_UNIT_LIMIT` · `SW_STAGE_STORAGE_BUFFER_LIMIT`)을 @p inoutList 뒤에 더합니다. 한도가 없는 형식은 넣지 않습니다.
         * @details 컴파일(`compileHLSL`)과 컴파일 계획(`--cook-shaders -shader-plan`)이 이 함수 하나로 같은 값을 얻는다. 계획에 이 값이 빠지면 shader-syntax-check 가 웹 · GL 의 한도 갈래를 보지 못한다.
         */
        static void appendTargetDefines( vector<ShaderMacroDefine>& inoutList, RHIBackend targetFormat );

        /**
         * @brief 요청마다 컴파일한 바이트코드의 해시입니다 — 컴파일 기록이 지금 소스 · 헤더 · 도구와 맞는 것만, 없거나 낡았으면 빈 값입니다. 컴파일하지 않습니다(쿠킹본 판정).
         * @details @p listDesc 는 `compileBatch` 에 넣는 것과 같다(엔진 define 은 안에서 더한다). 소스마다의 기록을 먼저 보고, 없으면 요청마다의 기록을 본다.
         */
        [[nodiscard]] static vector<optional<uint64>> findCurrentBytecodeHashes( const vector<ShaderCompileDesc>& listDesc );
        /**
         * @brief 컴파일 결과 @p result 가 요청 @p desc 에 지금도 맞으면 true 입니다(메모리 캐시). 입력을 기록하지 않은 결과는 맞을 수 없습니다.
         * @details 입력의 지금 해시는 @p session 이 든다 — 메모리 적중마다 기록의 include 를 하나씩 찾고 도장을 보지 않는다. 표가 낡는 때는 `RuntimeShaderBytecodeProvider` 가 정한다.
         */
        [[nodiscard]] static bool isResultCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc, ShaderCompileSession& session );

        /**
         * @brief 컴파일러 도구의 지문입니다. 컴파일러를 부르는 코드의 지문(`CookCodeDigest` "ShaderCompiler" — 인자 · 플래그를 고치면 저절로 바뀐다), Vulkan 타깃 버전, 설치된 컴파일러 버전(vcpkg 설치 기록)을 섞는다.
         * @details 소스 내용 해시만 보면 DXC 를 바꾸거나 옵션을 고쳐도 아무것도 다시 쿠킹하지 않는다. 슬롯 계약 숫자(시프트 포함)는 `binding_slots.hlsli` 에 있고 그 파일은 입력이다.
         *          엔진 define(`appendEngineDefines`)은 섞지 않는다 — 동작 키의 define 에 이미 들고, 글 키는 값이 글에 나온 셰이더만 갈라야 한다(정책 값 하나를 고쳐 모두 다시 컴파일하지 않는다).
         */
        static uint64 getToolchainDigest();
        /** @brief 지문 계산의 본체입니다. 입력만으로 정해집니다(테스트가 상수만으로 같은 값이 나오는지 확인합니다). */
        static uint64 makeToolchainDigest( uint64 compilerCodeDigest, uint32 vulkanTargetVersion, string_view compilerVersion );

        /**
         * @brief 셰이더 메시지 번호 @p id 의 글입니다. 컴파일이 셰이더 DDC 에 적어 둔 것을 읽는다(부를 때마다 디스크를 본다 — 부르는 쪽이 든다). 없으면 빈 값입니다.
         * @details 지난 실행이 컴파일해 둔 셰이더의 글도 찾는다. 이 실행이 컴파일한 글만 들고 있으면 DDC 적중인 셰이더의 메시지를 읽지 못한다.
         */
        [[nodiscard]] static optional<ShaderMessageText> findMessageText( uint32 id );

        /**
         * @brief DXC 의 `DxcCreateInstance` 주소입니다(`DxcCreateInstanceProc` 로 바꿔 쓴다). 라이브러리는 처음 부를 때 실행 파일 옆에서 한 번 로드한다. 없으면 nullptr 입니다.
         * @details 컴파일과 DXIL 리플렉션이 함께 쓰는 한 입구다. 핸들은 일부러 내리지 않는다 - 만든 DXC 객체(COM)가 프로세스 끝까지 쓰일 수 있고
         *          함수 정적의 소멸 순서에서 내리면 로더 잠금 아래 FreeLibrary 가 된다.
         */
        [[nodiscard]] static void* findDXCCreateInstance();

    private:
        /** @brief 결과 하나를 요청 칸 하나에 두는 입구입니다(워커에서 동시에 불린다 — 칸은 요청마다 하나라 겹치지 않는다). */
        using SlotWriteDelegate = Delegate<void( uint32 requestIndex, const ShaderCompileResult& result )>;

        /** @brief `compileBatch` 의 값 칸입니다. `vector::operator[]` 를 워커에서 부르지 않게 창(span)으로 쓴다. */
        template <typename TValue>
        struct TransformSlots
        {
            span<TValue>                          _slot;
            const ShaderCompileTransform<TValue>* _pTransform{ nullptr };

            void write( uint32 requestIndex, const ShaderCompileResult& result ) { _slot[requestIndex] = ( *_pTransform )( requestIndex, result ); }
        };

        /** @brief 묶음 컴파일의 본체입니다. 요청마다 @p writeSlot 을 꼭 한 번 부른다. */
        static void runBatch( const vector<ShaderCompileDesc>& listDesc, ShaderRecordScope recordScope, const SlotWriteDelegate& writeSlot );
    };

    template <typename TValue>
    vector<TValue> ShaderCompiler::compileBatch( const ShaderCompileKey& /*key*/, const vector<ShaderCompileDesc>& listDesc, ShaderRecordScope recordScope, const ShaderCompileTransform<TValue>& transform )
    {
        static_assert( std::is_same_v<TValue, bool> == false, "vector<bool> packs bits - workers would write the same byte; return uint8" );
        vector<TValue>         listValue( listDesc.size() );
        TransformSlots<TValue> slots{ span<TValue>( listValue.data(), listValue.size() ), &transform };
        runBatch( listDesc, recordScope, SW_DELEGATE_METHOD( SlotWriteDelegate, &TransformSlots<TValue>::write, &slots ) );
        return listValue;
    }
} // namespace sw
