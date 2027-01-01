/**
 * @file FrameGraphExecutor.cpp
 * @brief 렌더 그래프 패스 실행기입니다 — 그래프 짓기와 제출(수명, 커맨드 리스트, 뷰별 그래프, 뷰 엔진 상수, 트랜지언트 앨리어싱, 그래프 콜백, NaN 감시),
 *        패스 안의 드로우 기록(렌더 패스 열기, 그림자 타일 · 캐시 층, 바인딩 커밋, GPU 배치 · 입자, 쿠키 아틀라스 · 층 굽기, 풀스크린), 실행 원형이 함께 쓰는 기록 면과 모듈 확장 패스.
 * @details 패스 종류마다의 기록(실행 원형)은 여기 없다 — 원형마다 `<원형>PassExecutor.cpp` 가 몸통과 등록 줄을 든다(PassExecutorRegistration.h).
 *          프레임 패스의 실행은 `FramePassExecutor`, GPU 컬링은 `FrameGPUCulling`, HZB 짓기 · 가림 판정은 `HZBOcclusion` 이 맡는다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/FormatString.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Diagnostics/GPUBreadcrumbs.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIViewport.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIMeshVertexStreams.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Graphics/Texture/TextureLayerBakeRequest.h"
#include "Engine/Rendering/Renderer/Capture/IFrameCapture.h"
#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameSink.h"
#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameValidator.h"
#include "Engine/Rendering/Renderer/Extension/FrameExtensionPasses.h"
#include "Engine/Rendering/Renderer/Extension/IRenderExtension.h"
#include "Engine/Rendering/Renderer/Extension/RenderExtensionRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGPUCulling.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/Execute/ViewGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameAutoExposure.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameDisplayEncode.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameFog.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameUpscale.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/PostGradeConstants.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Rendering/Renderer/Frame/Resource/ShaderParameterBinder.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUTimestampSlotLayout.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewResources.h"
#include "Engine/Rendering/Renderer/Lighting/LightCookieAtlas.h"
#include "Engine/Rendering/Renderer/Lighting/ShadowFilter.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Environment/Surface/SurfaceDeformLayer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    /** @brief 멀티 드로우 한 번에 묶는 배치 수와, 다음 배치가 묶이지 못한 까닭입니다(목록 끝이면 `None`). */
    struct FrameGraphExecutor::DrawGroup
    {
        uint32         _count{ 1 };
        DrawGroupBreak _break{ DrawGroupBreak::None };
    };

    /** @brief `drawGPUBatches` 가 한 패스 동안 들고 가는 값입니다 — 그릴 배치 · 입자 자리, 지금 걸린 PSO · 정점 버퍼, 입자 커서, 그린 호출 수. */
    struct FrameGraphExecutor::BatchDrawState
    {
        vector_reference<const ShadowTileRef>              _listShadowTile{}; ///< 비어 있지 않으면 묶음마다 이 타일들을 차례로 그린다(타일 칸 뷰포트 · 루트 상수의 타일 원소 · 그 타일 슬롯의 인자)
        vector_reference<const GPUMeshBatch>               _listBatch{};
        const GPUMeshBatchPSO*                             _pBatchPSO{ nullptr }; ///< 지금 바퀴(보기 모드)의 변형 조건별 PSO(`FramePSOManager::tryGetBatchPSORow`)
        span<const uint32>                                 _listVariant{};        ///< 배치 번호 → 변형 조건 번호
        vector_reference<const GPUMeshBatchBinding>        _listBinding{};        ///< `_listBatch` 와 같은 구간의 렌더 쪽 값(`GPUScene::getOpaqueBatchBindings`)
        vector_reference<const GPUTransparentParticleSlot> _listParticleSlot{};
        const vector<uint32>*                              _pListOrder{ nullptr }; ///< 추가 뷰의 투명 패스가 도는 배치 순서(없으면 배치 번호 순서)
        RHIPipelineStateHandle                             _boundPSO{ 0 };         ///< 묶음이 슬롯 1 과 함께 건 PSO(배치마다 다를 수 있어 바뀔 때만 다시 건다). 패스 PSO 로 채우지 않는다 — 첫 묶음이 슬롯 1 을 걸어야 한다
        RHIBufferHandle                                    _boundVertexBuffer{ 0 };
        RHIBufferHandle                                    _slotStream{ 0 }; ///< 인스턴스 슬롯 스트림(슬롯 1)
        RHIBufferHandle                                    _argsBuffer{ 0 }; ///< 모든 컬링 슬롯의 간접 인자
        hashed_string                                      _passType{};
        const MaterialPassFilter*                          _pMaterialFilter{ nullptr };              ///< 이 패스가 그리는 머티리얼(패스 서술의 거르기 · 서술이 없으면 표의 기본값)
        uint32                                             _argsBase{ 0 };                           ///< 이 패스의 슬롯 구간이 시작하는 원소(`GPUCullLayout::getArgsBase`)
        ShadowCasterFilter                                 _casterFilter{ ShadowCasterFilter::All }; ///< 그림자 캐시의 정적 · 움직임 거르기(패스 컨텍스트의 값)
        uint8                                              _highlightStyleFilter{ 0 };               ///< 강조 패스가 그리는 방식의 비트(`shouldDrawHighlightBatch`). 0 이면 거르지 않는다
        uint32                                             _batchOffset{ 0 };                        ///< 간접 인자 슬롯의 시작(불투명 다음 투명)
        uint32                                             _particleSlotCursor{ 0 };
        uint32                                             _drawCallCount{ 0 };
        bool                                               _bMerge{ false };        ///< 연속 배치를 멀티 드로우 한 번으로 묶는지
        bool                                               _bMeshletDraws{ false }; ///< 지금 바퀴가 meshlet 배치를 meshlet 인자로 그리는지(뒷면 컬링 패스 · Lit — 컬링 슬롯에 인자가 없으면 배치 인자)

        /** @brief @p batchIndex 배치를 그릴 PSO 입니다. */
        const GPUMeshBatchPSO& getBatchPSO( uint32 batchIndex ) const;
    };

    /**
     * @brief 뷰 하나의 기록이 바꾸는 상태 전부입니다 — 패스 시드, 패스 문맥 칸, 그래프 추적 상태, 뷰 자원 표, ViewCB 표, 리스트. 그래프 콜백은 문맥의 `_pUserData` 로 받는다.
     * @details 뷰마다 하나라 여러 뷰를 워커가 동시에 기록해도 나누어 쓰는 것이 없다(언리얼이 뷰마다 명령 리스트 · 뷰 상태를 두는 것과 같다). 그래프의 계획 · PSO · 장면 버퍼는 함께 읽는다.
     */
    struct FrameGraphExecutor::ViewRecord
    {
        const RenderGraph*      _pGraph{ nullptr };
        FrameViewTarget*        _pView{ nullptr };
        const FramePassContext* _pSeed{ nullptr }; ///< 패스마다 베끼는 시드. 주 시점은 `FrameRenderState::_frameContext`, 추가 뷰는 `_extraSeed` 다
        FramePassContext        _extraSeed{};      ///< 주 시점의 시드에서 출발해 이 뷰의 값만 덮은 것
        /**
         * @brief 뷰 그래프 엔진 자원(`ViewGraphResource`)의 이 뷰 핸들입니다(칸 0). `registerViewResources` 가 비우고 다시 채운다.
         * @details 기록 중에는 읽기만 한다. 첨부는 넣지 않는다 — 첨부는 뷰의 풀이 이름으로 준다.
         */
        RenderGraphImportedResourceTable _resourceTable;
        /**
         * @brief 패스 번호(`RenderGraphPassContext::_payload`)마다의 컨텍스트입니다. 뷰마다 시드를 대입해 쓴다 — 용량이 남아 힙을 건드리지 않는다.
         * @details 패스마다 지역 복사본을 만들면 상수 값 목록과 레지스트리 맵이 프레임마다 패스 수만큼 새로 늘어난다. 크기는 기록 전(`beginViewRecord`)에 맞춘다.
         */
        FramePassContextSlots       _passContextSlots;
        RenderGraphExecutionContext _graphContext;
        SharedConstantBufferTable   _viewCbTable; ///< 이 뷰가 한 번 올린 ViewCB 의 슬롯 표
        /// @brief 아래 셋은 추가 뷰를 워커가 기록할 때만 쓴다(`prepareViewRuns`).
        RenderGraph::PreparedRun    _graphRun;
        unique_ptr<IRHICommandList> _pCommandList;
        RHIClosedCommandList        _closed{};

        /** @brief 굳힌 실행을 제 리스트에 기록해 닫습니다(태스크 몸통). */
        void record()
        {
            SW_PROFILE_SCOPE( "RT.View.record" );
            _pCommandList->beginCommandList();
            _pGraph->recordRun( _graphRun, _graphContext, *_pCommandList );
            transitionViewOutputToRead( *_pView, *_pCommandList );
            _closed = _pCommandList->closeCommandList();
        }
    };

    // PassCB g_DisplayOutput 의 y(톤 곡선) · w(화면 버퍼)는 열거 값 그대로 간다 — 셰이더 번호(binding_slots.h)와 어긋나면 여기서 컴파일이 멈춘다.
    static_assert( static_cast<uint32>( RenderViewScreenBuffer::None ) == SW_SCREEN_BUFFER_NONE && static_cast<uint32>( RenderViewScreenBuffer::AmbientOcclusion ) == SW_SCREEN_BUFFER_AMBIENT_OCCLUSION );
    static_assert( static_cast<uint32>( RenderViewScreenBuffer::Velocity ) == SW_SCREEN_BUFFER_VELOCITY && static_cast<uint32>( RenderViewScreenBuffer::PreTonemapHDRColor ) == SW_SCREEN_BUFFER_PRE_TONEMAP_HDR_COLOR );
    static_assert( static_cast<uint32>( RenderViewScreenBuffer::ExposureFalseColor ) == SW_SCREEN_BUFFER_EXPOSURE_FALSE_COLOR );
    static_assert( static_cast<uint32>( ToneCurve::Reinhard ) == SW_TONE_CURVE_REINHARD && static_cast<uint32>( ToneCurve::ACES ) == SW_TONE_CURVE_ACES );
    static_assert( static_cast<uint32>( ToneCurve::Agx ) == SW_TONE_CURVE_AGX && static_cast<uint32>( ToneCurve::LUT ) == SW_TONE_CURVE_LUT );

    namespace
    {
        /// 블룸 세기(y) · 무릎(z)의 고정 값입니다. 문턱(x) · 산란(w)은 뷰의 후처리 값이 채운다.
        constexpr float4 kDefaultBloomParams{ 0.0f, 0.65f, 0.25f, 0.0f };

        /**
         * @brief 장벽 누락 찾기(`-gv_serializePasses`)가 패스마다, 셰이더 메시지 링이 프레임마다 거는 전역 장벽입니다. `IRHICommandList::fullBarrier` 는 개발 구성에만 있다.
         * @details 템플릿이라 `SW_DEV_ONLY_FUNCTION` 이 배포에서 nullptr 일 때 만들어지지 않는다(본문의 호출이 배포 구성에서 검사되지 않는다).
         */
        template <typename TCommandList>
        void issueFullBarrier( IRHICommandList& cmd )
        {
            static_cast<TCommandList&>( cmd ).fullBarrier();
        }
        /// 피사계 심도 착란원 반지름의 상한(px)입니다. depth_of_field.hlsl 의 탭 16 개가 이 반지름 안에 퍼지므로, 더 키우면 탭 사이가 벌어져 고리 무늬가 보인다.
        constexpr float32 kMaxDepthOfFieldRadiusPixels = 8.0f;
        /// 센서 높이(mm, `DepthOfFieldSettings::_sensorHeight`)를 m 로 바꾸는 비율입니다.
        constexpr float32 kMillimetersPerMeter = 1000.0f;

        /**
         * @brief 뷰 패스의 첨부 접근 하나를 @p inoutListAccess 에 더합니다. 이미 있는 첨부면 쓰기 접근만 덮는다 — 한 첨부를 읽고 쓰는 패스는 쓰기 하나다
         *        (그래프가 레벨에서 하던 합치기와 같고, 접근 판 `addPass` 는 한 패스 한 자원 한 접근이다).
         */
        void addAttachmentAccess( vector<RenderGraphResourceAccess>& inoutListAccess, const hashed_string& name, RenderGraphAccess access )
        {
            for ( RenderGraphResourceAccess& existing : inoutListAccess )
            {
                if ( existing._resource != name )
                    continue;
                if ( RenderGraphResourceAccess::isRenderGraphWriteAccess( access ) )
                    existing._access = access;
                return;
            }
            inoutListAccess.push_back( RenderGraphResourceAccess{ name, access, RHIViewableType::Texture } );
        }

        struct FrameGraphExecutorInternal
        {
            static constexpr float32 kCocDiameterDivisor = 4.0f; ///< 얇은 렌즈 착란원 식의 4 — 초점 길이(센서 높이 · s / 2)의 제곱에서 나온다
            static constexpr float32 kFallbackTexelSize  = 0.001f;
            static constexpr float32 kOutlineThickness   = 0.02f;

            /** @brief 어느 패스가 멀티샘플 첨부를 @p name 에 풀면(리졸브) true 입니다. */
            static bool isResolveTarget( const RenderPipelineDesc& desc, const hashed_string& name )
            {
                return ContainerUtil::containsIf( desc._listPass, [&desc, &name]( const RenderGraphPassDesc& pass )
                {
                    if ( RenderPassTypeInfo::find( pass._type ).isSourceCopy() == false || VectorUtil::contains( pass._listOutput, name ) == false )
                        return false;
                    const RenderGraphPassDesc::ResolvedAttachment* const pInput  = pass.findInputByRole( EngineTextureRole::SourceColor );
                    const RenderPassAttachment* const                    pSource = pInput != nullptr ? desc.findAttachment( pInput->_attachment ) : nullptr;
                    return pSource != nullptr && pSource->isMultisample();
                } );
            }

            /** @brief 아틀라스의 정사각 칸 하나를 덮는 뷰포트다(그림자 타일 · 쿠키 칸). */
            static RHIViewport makeCellViewport( uint32 x, uint32 y, uint32 size )
            {
                const float32 cellSize = static_cast<float32>( size );
                return RHIViewport{ static_cast<float32>( x ), static_cast<float32>( y ), cellSize, cellSize };
            }

            /** @brief 구조 버퍼가 뷰까지 있으면 이름 칸에 걸고 원소 수 상수를 싣는다. 걸었으면 true 다(부르는 쪽이 딸린 상수를 더 싣는다). */
            static bool registerCountedBuffer( FramePassContext& context, EngineStructuredBuffer slot, const RHIStructuredBuffer& buffer, EngineConstant countConstant,
                                               uint32 count )
            {
                if ( buffer._buffer == nullptr || buffer._srv == kInvalidDescriptorIndex )
                    return false;
                context._resourceRegistry.registerBuffer( slot, buffer._buffer, buffer._srv );
                context._passValues.setUint( EngineConstantNames::getBuiltin().get( countConstant ), count );
                return true;
            }

            /** @brief 그림자 캐시의 거르기(@p filter)가 이 배치를 그리게 하면 true 입니다(`GPUMeshBatch::_bStaticShadowCaster`). */
            static bool shouldDrawCasterBatch( ShadowCasterFilter filter, const GPUMeshBatch& batch )
            {
                const bool bStatic = batch._bStaticShadowCaster != SW_FALSE;
                return filter == ShadowCasterFilter::All || ( filter == ShadowCasterFilter::StaticOnly ) == bStatic;
            }
        };

        /**
         * @brief 패스 상수를 쓰고 소멸에서 되돌립니다. 이름은 엔진 패스 상수 칸(PassCB)의 이름이라 같은 컨텍스트의 뒤 드로우가 같은 칸을 읽습니다 — 쓰기 전의 값을 떠 두었다가
         *        되돌립니다(없던 칸은 지웁니다). 되돌리지 않으면 그리기 호출 하나가 빌린 칸의 값이 같은 콜백의 뒤 그리기를 바꾼다.
         */
        class ScopedExtensionConstant
        {
        public:
            ScopedExtensionConstant( FramePassContext& context, LinearAllocator& frameArena, vector_reference<const ExtensionConstant> listConstant )
                : _context{ context }
                , _listSaved{ FrameAllocator<Saved>{ frameArena } }
            {
                apply( listConstant.data(), static_cast<uint32>( listConstant.size() ) );
            }
            ~ScopedExtensionConstant()
            {
                for ( const Saved& saved : _listSaved )
                {
                    if ( saved._bExisted )
                        _context._passValues.setFloat4( saved._name, saved._value );
                    else
                        _context._passValues.remove( saved._name );
                }
            }
            ScopedExtensionConstant( const ScopedExtensionConstant& )            = delete;
            ScopedExtensionConstant& operator=( const ScopedExtensionConstant& ) = delete;

        private:
            void apply( const ExtensionConstant* pConstant, uint32 count )
            {
                for ( uint32 index = 0; index < count; ++index )
                {
                    Saved saved;
                    saved._name = pConstant[index].getName();
                    uint32       valueSize{ 0 };
                    const uint8* pBytes = _context._passValues.find( saved._name, valueSize );
                    if ( pBytes != nullptr && valueSize == sizeof( float4 ) )
                    {
                        saved._bExisted = true;
                        Memory::copy( &saved._value, pBytes, sizeof( float4 ) );
                    }
                    _listSaved.push_back( saved );
                    _context._passValues.setFloat4( saved._name, pConstant[index].getValue() );
                }
            }

        private:
            struct Saved
            {
                hashed_string _name{};
                float4        _value{};
                bool          _bExisted{ false };
            };
            FramePassContext&                    _context;
            vector<Saved, FrameAllocator<Saved>> _listSaved; ///< 프레임 아레나(그리기 호출마다 만들고 버린다, 힙을 건드리지 않는다)
        };
    } // namespace

    FrameGraphExecutor::~FrameGraphExecutor() = default;

    FrameGraphExecutor::FrameGraphExecutor( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, FrameRenderState& state, FramePSOManager& psoManager,
                                            FrameAutoExposure& autoExposure, FrameUpscale& upscale, FrameFog& fog, FrameExtensionPasses& extensionHost, IFrameCapture* pCapture,
                                            FrameDisplayEncode& displayEncode, FrameGPUCulling& gpuCulling )
        : _pDevice{ pDevice }
        , _pipelineResource{ pipeline }
        , _state{ state }
        , _psoManager{ psoManager }
        , _autoExposure{ autoExposure }
        , _upscale{ upscale }
        , _fog{ fog }
        , _extensionHost{ extensionHost }
        , _pCapture{ pCapture }
        , _displayEncode{ displayEncode }
        , _gpuCulling{ gpuCulling }
        , _framePassExecutor{ pDevice, state, psoManager, gpuCulling }
        , _frameGraphContext{}
        , _pMainView{ &state.getMainView() }
        , _pCommandOwnerDevice{ nullptr }
        , _frameCommand{}
        , _asyncComputeCommand{}
        , _frameResumeCommand{}
        , _pCmd{ nullptr }
        , _pHeldPrepass{ nullptr }
        , _pMainRecord{ make_unique<ViewRecord>() }
        , _serialViewCommandList{}
        , _frameEndCommandList{}
        , _pLastSwapchainWriter{ nullptr }
        , _pMainOutputCanvasView{ nullptr }
        , _frameArena{}
        , _drawCounters{}
    {
        _pDebugChecks = IRenderFrameValidator::create(); // 개발 도구가 등록한 만들기 함수가 없으면(배포 · 전용 서버) 비어 있다
    }

    void FrameGraphExecutor::ensureResources()
    {
        _gpuCulling.ensureResources();
        _framePassExecutor.ensureResources();
        ensureNanCheck();
    }

    void FrameGraphExecutor::ensureNanCheck()
    {
        if ( _pDebugChecks != nullptr && _pDebugChecks->initializeNanCheck( _pDevice ) == false )
            FatalFormat::reportFatalError( "The NaN check is on but its counters could not be created - see the log above" );
    }

    void FrameGraphExecutor::releaseResources()
    {
        _framePassExecutor.releaseResources();
        _gpuCulling.releaseResources();
        if ( _pDebugChecks != nullptr )
            _pDebugChecks->release( _pDevice );
        _listExtraRecord.clear();
        _serialViewCommandList.reset();
        _frameEndCommandList.reset();
    }

    void FrameGraphExecutor::clearDevice()
    {
        // 리소스 상태 추적은 이름에서 상태를 찾는 구조라 디바이스가 바뀌어도 살아남는다. 새 디바이스의 텍스처는 다시 Undefined 다.
        // 지우지 않으면 첫 프레임이 "이미 렌더 타깃 상태" 로 믿고 배리어를 건너뛴다.
        _pMainRecord->_graphContext.reset();
        _listExtraRecord.clear();
        _frameGraphContext.reset();
        _frameCommand.reset();
        _asyncComputeCommand.reset();
        _pHeldPrepass = nullptr;
        _frameResumeCommand.reset();
        _serialViewCommandList.reset();
        _frameEndCommandList.reset();
        _pCommandOwnerDevice = nullptr;
        _pCmd                = nullptr;
    }

    bool FrameGraphExecutor::prepareCommandList( IRHIDevice* pDevice, [[maybe_unused]] const utf8* pCallerName )
    {
        if ( _frameCommand && _pCommandOwnerDevice != pDevice )
        {
            // 리스트는 만든 디바이스의 것이다.
            _frameCommand.reset();
            _asyncComputeCommand.reset();
            _pHeldPrepass = nullptr;
            _frameResumeCommand.reset();
            _listExtraRecord.clear();
            _serialViewCommandList.reset();
        }

        if ( _frameCommand == nullptr )
            _frameCommand = pDevice->createCommandList();

        _pCommandOwnerDevice = pDevice;
        _pCmd                = _frameCommand.get();

        if ( _pCmd == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.CreateCommandListReturnedNull", "%#: createCommandList returned null", pCallerName );
            return false;
        }

        return true;
    }

    bool FrameGraphExecutor::isRecordingDraws( const FramePassContext& context ) const
    {
        return _state._devSettings._bRecordDraws != SW_FALSE && isExtraView( *context._pView ) == false;
    }

    bool FrameGraphExecutor::isDrawMergeEnabled() const
    {
        return _state._settings._bDrawMerge != SW_FALSE;
    }

    bool FrameGraphExecutor::submitGraph( IRHIDevice* pDevice )
    {
        // 그래프 밖 그리기(비 가림 맵 · 가상 그림자 페이지 · 쿠키 아틀라스)는 주 시점의 시드로 그린다 — ViewCB 도 주 시점의 표에 올리고, 주 그래프가 시작할 때 표를 비운다(`beginViewRecord`).
        _state._frameContext._pView        = _pMainView;
        _state._frameContext._pViewCbTable = &_pMainRecord->_viewCbTable;
        _pMainRecord->_viewCbTable.reset();
        _frameArena.reset(); // 앞 프레임의 아레나 목록(`FrameAllocator`)은 모두 사라졌다(기록 지역 목록만 잡는다)
        _graphBarriers.beginFrame();

        _pCmd->beginCommandList();
        _drawCounters.reset();

        // 프레임의 첫 GPU 명령 위치다(Shipping 포함 — 자동 렌더 배율의 입력). 패스 시간 합과 이 값의 차이가 "패스 밖의 GPU 시간"(컴퓨트
        // 프리패스, 업로드, 배리어)이다. 쓸지는 시계가 정한다(`GPUFrameTimer::readBack`).
        _state._gpuFrameClock.writeFrameBegin( *_pCmd );
        // 프레임 업로드 단계 — 파이프라인 XML 의 패스가 아니라 실행기가 첫 리스트 맨 앞에 고정으로 기록한다(언리얼 RDG 초기 업로드 · 유니티 SRP 프레임 시작 CommandBuffer).
        // 정점 풀의 GPU 복사가 여기 든다 — 어느 파이프라인이든 그리기보다 먼저 풀이 채워진다.
        // 시작하지 못한 프레임은 여기 오지 않는다(`RenderThread::executeFrameBody` · `SceneCapture` 가 그리지 않는다).
        SW_ASSERT( pDevice->isFrameStarted() );
        {
            SW_PROFILE_SCOPE( "RT.Submit.frameUploads" );
            _state._gpuScene.recordFrameUploads( *_pCmd, *pDevice );
            // 스킨 원본 풀이 자란 프레임의 옛 버퍼 → 새 버퍼 복사다. 스키닝 컴퓨트가 읽기 전이다.
            _state._deform._meshMorphPool.recordPendingCopies( *_pCmd, *pDevice );
            // 실시간 프로브의 복셀 칠하기가 읽을 위치 흐름의 GPU 복사도 같은 단계다.
            _state._probeUpdater.recordUploads( *_pCmd );
            // 셋업이 새로 만든 화면 대상(HDR 의 두 RT)도 이 단계에서 비운다. 화면 쓰기는 Load 로 연다.
            _displayEncode.recordPendingClear( *_pCmd );
            // 정점 대조 · RHI 계약 검사는 주 렌더러만 한다(요청 하나를 한 렌더러가 꺼낸다). 개발 도구를 짓지 않은 구성은 `create` 가 비어 늘 건너뛴다.
            if ( _state._host.isMainRenderer() && _pDebugChecks != nullptr )
                _pDebugChecks->recordAfterFrameUploads( *_pCmd, *pDevice, _state._gpuScene );
        }
#if SW_PROFILE_COMPILED
        // 프레임 그래프 구간은 프로파일러 기록 중일 때만 쓴다. 게이트는 패스 타임스탬프와 같다(`onGraphPassExecute`).
        const bool bWriteGPUTime = _state._gpuPassTimeline.isRecording() && GPUTimestampSlotLayout::kComputeEnd < pDevice->getTimestampSlotCount();
        if ( bWriteGPUTime )
            _pCmd->writeTimestamp( GPUTimestampSlotLayout::kComputeBegin );
#endif

        // 프레임 그래프(파이프라인 XML 의 `_listFramePass`) — 깊이 히스토리 · 입자 · 변형 · 컬링 · 라이트 그리드 등, 이번 프레임에 그리는 모든 뷰의 몫이다.
        // 순서는 XML 의 자원 읽기 · 쓰기가 정한다. 앞 프레임들의 셰이더 assert · NaN 기록이 도착했으면 로그로 낸다(몇 프레임 늦다).
        {
            SW_PROFILE_SCOPE( "RT.Submit.frameGraph" );
            if ( _pDebugChecks != nullptr )
                _pDebugChecks->pollNanCheck();
            recordFrameGraph( pDevice );
            drawRainOcclusion();      // 컬링 뒤 · 모든 뷰 앞 — 이번 프레임의 뷰가 같은 맵을 읽는다
            drawVirtualShadowPages(); // 같은 자리 — 모든 뷰가 같은 페이지 풀을 읽는다
            // 월드 공간 UI 의 렌더 텍스처다. 장면 뷰가 그 텍스처를 읽기 전에 먼저 제출하는 프리패스 리스트(같은 큐)로 그린다.
            _state._canvasRenderer.drawTargets( *_pCmd, _psoManager.getCache() );
            // 2D 빛 쿠키 아틀라스 — 새로 칸을 받은 쿠키만 그 칸에 그린다. 빛 받는 스프라이트 패스가 읽기 전에 같은 프리패스 리스트에서 끝난다.
            drawLightCookieAtlas();
            // UV 공간 층 굽기(피부 화장 · 문신 · 번짐) — 구운 텍스처를 머티리얼이 읽기 전에 같은 프리패스 리스트에서 끝난다.
            drawTextureLayerBakes();
        }

#if SW_PROFILE_COMPILED
        if ( bWriteGPUTime )
            _pCmd->writeTimestamp( GPUTimestampSlotLayout::kComputeEnd );
#endif

        // 프리패스 리스트를 먼저 닫아 큐에 낸다. 뷰마다의 리스트와 병렬 패스 리스트보다 인다이렉트 인자 준비가 GPU 타임라인에서 먼저 끝나게 하려는 것이다
        // (같은 큐의 ExecuteCommandLists 호출 순서가 곧 실행 순서다).
        {
            SW_PROFILE_SCOPE( "RT.Submit.closePrepass" );
            _pHeldPrepass = _pCmd;
            // 포크를 미룬 프레임은 큐 제출이 비싸다(드라이버 안에서 수십 ~ 수백 us) — 뷰를 워커가 기록하는 동안 낸다(`makePrepassJob`). 나머지 프레임은 줄에 넣기만 해 여기서 낸다.
            if ( _state._frameGraph.hasHeldAsyncBatch() == false )
                submitPrepass();
        }
        _pCmd = nullptr;

        // 주 출력의 캔버스는 주 출력에 마지막으로 그리는 뷰가 그린다. 화면 사각형 뷰는 주 시점 뒤에 겹치므로, 주 시점이 그리면 그 뷰가 UI 를 덮는다.
        // 뷰마다의 계획이 이 값으로 Canvas 를 빼므로(`registerViewResources`) 어느 뷰를 그리기보다 먼저 정한다.
        _pMainOutputCanvasView = &_state.getMainView();
        for ( const unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            if ( pView->_bRenderThisFrame == SW_TRUE && pView->_output._type == RenderViewOutputType::ScreenRect )
                _pMainOutputCanvasView = pView.get();
        }
        // 주 시점이 읽는 렌더 텍스처(CCTV 모니터)를 먼저 낸다. 그릴 뷰는 프레임 그래프 기록(컬링이 준비 못 한 뷰를 뺀다)이 끝나면 정해지고 이 사이에 바뀌지 않는다.
        bool bViewsPrepared = false;
        {
            SW_PROFILE_SCOPE( "RT.Submit.renderTextureViews" ); // 주 시점과 함께 기록하는 프레임은 준비만 든다 — 기록 · 제출은 아래 `RT.Submit.mainGraph` 다
            bViewsPrepared = prepareOrRenderTextureViews( *pDevice );
        }

        bool bOk = false;
        {
            SW_PROFILE_SCOPE( "RT.Submit.mainGraph" );
            bOk = bViewsPrepared ? executeMainGraphWithViews( *pDevice ) : executeMainGraph( pDevice );
        }
        submitPrepass(); // 주 시점이 낸 것 없이 돌아온 프레임(빈 계획 · 실패)에 남은 프리패스다
        // 그래프가 끝난 주 시점의 패스 출력을 NaN · Inf 감시 컴퓨트로 훑는다(진단 정책이 NaN 감시를 켰을 때만).
        scanPassOutputsForNan( pDevice );

        SW_PROFILE_SCOPE( "RT.Submit.afterMainGraph" );
        // 화면 사각형 뷰(분할 화면, PiP)는 주 시점 위에 겹친다.
        renderExtraViewsOfType( pDevice, RenderViewOutputType::ScreenRect );
        // 호스트 타깃 뷰(에디터 씬 뷰)는 자기 RT 에 그린다. 이번 프레임에 그린 렌더 텍스처(CCTV)를 읽을 수 있도록 마지막에 그린다.
        renderExtraViewsOfType( pDevice, RenderViewOutputType::ViewportTarget );
        recordFrameTail( pDevice );
        // 다음 프레임의 깊이 히스토리가 이번 프레임의 장면 깊이와 짝이 되도록 뷰-투영을 적는다.
        _framePassExecutor.rememberDepthHistoryViews();
        // 그래프가 낸 전이 수 — 손 전이를 그래프로 옮기는 단계(렌더 그래프 접근 핸들 ②)마다 이 수가 늘지 않아야 한다.
        SW_PROFILE_COUNT( ProfileKey::kGraphTransitions.c_str(), _graphBarriers.getTransitionCount() );
        return bOk;
    }

    void FrameGraphExecutor::submitPrepass()
    {
        if ( _pHeldPrepass == nullptr )
            return;
        _state._frameGraph.submitHeldAsyncBatch(); // 포크 앞 조각 → 비동기 묶음 → 포크 뒤 조각
        _pCommandOwnerDevice->executeCommandList( _pHeldPrepass->closeCommandList() );
        _pHeldPrepass = nullptr;
    }

    Delegate<void()> FrameGraphExecutor::makePrepassJob()
    {
        if ( _pHeldPrepass == nullptr )
            return {};
        return SW_DELEGATE_METHOD( Delegate<void()>, &FrameGraphExecutor::submitPrepass, this );
    }

    void FrameGraphExecutor::recordFrameTail( IRHIDevice* pDevice )
    {
        // 결과를 읽은 뷰가 없어도(뷰 그래프 없음 · 실패) 프레임 그래프의 비동기 묶음은 여기서 반드시 조인한다.
        _state._frameGraph.joinPendingAsync( nullptr );
        // 마지막 패스가 어느 리스트(병렬 조각 · 추가 뷰)에서 끝나든 그 뒤에 제출되는 작은 리스트 하나다(같은 큐는 제출 순서로 실행된다).
        const bool bShowsBufferView   = _pDebugChecks != nullptr && _state._host.isMainRenderer();
        const bool bNeedsCullReadback = _framePassExecutor.needsCullReadbackAfterViews();
        const bool bCopiesNothing     = bShowsBufferView == false && bNeedsCullReadback == false;
        if ( bCopiesNothing && _state._gpuFrameClock.isWritingFrame() == false )
            return;
        if ( _frameEndCommandList == nullptr )
            _frameEndCommandList = pDevice->createCommandList();
        IRHICommandList* pCmd = _frameEndCommandList.get();
        if ( pCmd == nullptr )
            return;
        pCmd->beginCommandList();
        if ( bNeedsCullReadback )
            _framePassExecutor.requestCullResultReadback( *pCmd );
        // 버퍼 보기는 비동기 컴퓨트가 쓴 버퍼도 복사하므로 조인 뒤인 프레임 끝이다. 그래프가 되돌려 둔 접근(등록 접근)에서 읽고, 뷰 그래프도 끝에 그 접근으로 되돌린다.
        if ( bShowsBufferView )
            _pDebugChecks->recordAfterFrameGraph( *pCmd, pDevice, _importedResourceTable, _frameGraphContext, _psoManager.getCache() );
        _state._gpuFrameClock.writeFrameEnd( *pCmd );
        pDevice->executeCommandList( pCmd->closeCommandList() );
    }

    void FrameGraphExecutor::onFrameGraphQueueBoundary( IRHICommandList& cmd, RenderGraphQueueBoundary boundary )
    {
        // 컴퓨트 큐 시각을 그래픽스 시계에 댈 수 없으면 조각 사이를 적지 않는다 — 빼면 컴퓨트가 도는 시간까지 빠진다(`GPUFrameTimer::measureBusyMicro`).
        // shortcut: 그런 장치는 조각 사이의 유휴를 비용으로 센다, 그런 장치에서 자동 배율이 낮게 잡히면 시계 대조를 더한다. 능력은 타임스탬프를 켠 뒤에야 서므로 부를 때마다 묻는다.
        if ( _pDevice != nullptr && _pDevice->isComputeQueueTimestampComparable() )
            _state._gpuFrameClock.writeQueueBoundary( cmd, boundary );
    }

    void FrameGraphExecutor::renderExtraViewsOfType( IRHIDevice* pDevice, RenderViewOutputType outputType )
    {
        collectExtraViews( outputType );
        renderCollectedViews( *pDevice );
    }

    bool FrameGraphExecutor::prepareOrRenderTextureViews( IRHIDevice& device )
    {
        collectExtraViews( RenderViewOutputType::RenderTexture );
        // 주 시점이 병렬 기록을 못 하는 프레임(`executeMainGraph` 의 판정 — 슬롯 수를 아직 재지 않음)은 따로 그린다. 뷰 하나도 묶는다: 겹칠 상대가 주 시점이다.
        const bool bMainMeasured  = _state.getMainView()._constantSlotCount > 0 && _state._graph.getCompiledPassCount() > 1;
        const bool bCanRecordBoth = _listScratchView.empty() == false && bMainMeasured && canRecordViewsOnWorkers( device );
        if ( bCanRecordBoth == false || ensureViewCommandLists( device ) == false )
        {
            renderCollectedViews( device );
            return false;
        }
        prepareViewRuns();
        return true;
    }

    void FrameGraphExecutor::collectExtraViews( RenderViewOutputType outputType )
    {
        _listScratchView.clear();
        for ( size_t viewIndex = FrameRenderState::kFirstExtraViewIndex; viewIndex < _state._listView.size(); ++viewIndex )
        {
            FrameViewTarget& view = *_state._listView[viewIndex];
            if ( view._bRenderThisFrame == SW_TRUE && view._output._type == outputType )
                _listScratchView.push_back( &view );
        }
    }

    void FrameGraphExecutor::renderCollectedViews( IRHIDevice& device )
    {
        if ( _listScratchView.empty() )
            return;
        // 뷰 하나를 일감 하나로 통째로 기록한다. 뷰 하나의 기록(0.2 ~ 0.4 ms)은 워커를 깨우고 합치는 비용(`RenderGraph` 의 조각 고르기가 쓰는 34 us)보다 훨씬 커서 둘부터 나눈다.
        const bool bOnWorkers = _listScratchView.size() > 1 && canRecordViewsOnWorkers( device );
        if ( bOnWorkers && ensureViewCommandLists( device ) )
            recordViewsOnWorkers( device );
        else
            recordViewsInOrder( device );
    }

    bool FrameGraphExecutor::canRecordViewsOnWorkers( const IRHIDevice& device ) const
    {
        if ( _state._pTaskManager == nullptr || device.getCapabilities()._bParallelCommandRecording == SW_FALSE )
            return false;
        // 모듈 확장 패스는 게임 모듈의 실행 콜백이다 — 같은 콜백을 두 스레드가 함께 부르지 않는다. 컴파일하지 못한 그래프는 직렬 경로가 알린다.
        if ( _extensionHost.getPasses().empty() == false || _state._graph.getCompiledPassCount() == 0 )
            return false;
        // 상수 슬롯 수를 재지 않은 뷰가 있으면 이번 프레임은 직렬로 잰다 — 병렬 기록은 슬롯을 늘릴 수 없다(`EngineConstantRing::reserveForRecording`).
        return ContainerUtil::containsIf( _listScratchView, []( const FrameViewTarget* pView )
        { return pView->_constantSlotCount == 0; } ) == false;
    }

    bool FrameGraphExecutor::ensureViewCommandLists( IRHIDevice& device )
    {
        while ( _listExtraRecord.size() < _listScratchView.size() )
        {
            _listExtraRecord.push_back( make_unique<ViewRecord>() );
        }
        for ( size_t viewIndex = 0; viewIndex < _listScratchView.size(); ++viewIndex )
        {
            unique_ptr<IRHICommandList>& pCommandList = _listExtraRecord[viewIndex]->_pCommandList;
            if ( pCommandList == nullptr )
                pCommandList = device.createCommandList();
            if ( pCommandList == nullptr )
                return false;
        }
        return true;
    }

    void FrameGraphExecutor::recordViewsOnWorkers( IRHIDevice& device )
    {
        prepareViewRuns();
        recordTasksOnWorkers( device );
        submitViewRuns( device, _listScratchView.size() );
    }

    void FrameGraphExecutor::prepareViewRuns()
    {
        // 준비(시드 · 뷰 자원 등록 · 계획 고르기)는 그래프와 디바이스를 바꾸므로 여기서 차례로 하고, 기록만 나눈다. 뷰들은 텍스처를 나눠 쓰므로(`SharedTransientTexturePool`)
        // GPU 는 뷰 차례대로 돌아야 한다 — 기록이 어느 순서로 끝나든 제출은 뷰 차례다.
        _listScratchRecordTask.clear();
        for ( size_t viewIndex = 0; viewIndex < _listScratchView.size(); ++viewIndex )
        {
            ViewRecord&      record = *_listExtraRecord[viewIndex];
            FrameViewTarget& view   = *_listScratchView[viewIndex];
            prepareExtraViewRecord( record, view );
            if ( _state._graph.prepareRun( record._graphRun ) == false )
                FatalFormat::reportFatalError( "뷰 그래프가 컴파일된 뒤 실행을 굳히지 못했다 - 준비한 뷰를 빼고 낼 수 없다" ); // `canRecordViewsOnWorkers` 가 컴파일된 그래프만 보낸다
            _listScratchRecordTask.push_back( SW_DELEGATE_METHOD( Delegate<void()>, &ViewRecord::record, &record ) );
        }
    }

    void FrameGraphExecutor::recordTasksOnWorkers( IRHIDevice& device )
    {
        uint32 measuredSlotCount = 0;
        for ( const FrameViewTarget* const pView : _listScratchView )
        {
            measuredSlotCount += pView->_constantSlotCount;
        }
        EngineConstantRing& ring = _state._engineCbRing;
        ring.reserveForRecording( measuredSlotCount );
        const uint32 firstSlot = ring.getAllocatedSlotCount();
        {
            const IRHIDevice::ScopedPassRecording recordingScope{ device };
            RenderGraph::recordOnWorkers( *_state._pTaskManager, device, _listScratchRecordTask, makePrepassJob() );
        }
        // 커서는 뷰를 가르지 않는다 — 함께 기록한 뷰들이 잰 수보다 많이 받았으면 늘어난 비율을 뷰마다 똑같이 올린다.
        const uint32 usedSlotCount = ring.getAllocatedSlotCount() - firstSlot;
        if ( usedSlotCount <= measuredSlotCount )
            return;
        for ( FrameViewTarget* const pView : _listScratchView )
        {
            pView->_constantSlotCount = static_cast<uint32>( MathUtil::divideAndRoundUp<uint64>( static_cast<uint64>( pView->_constantSlotCount ) * usedSlotCount, measuredSlotCount ) );
        }
    }

    void FrameGraphExecutor::submitViewRuns( IRHIDevice& device, size_t viewCount )
    {
        for ( size_t viewIndex = 0; viewIndex < viewCount; ++viewIndex )
        {
            ViewRecord& record = *_listExtraRecord[viewIndex];
            _state._graph.joinAsyncBeforeRun( record._graphRun );
            device.executeCommandList( std::move( record._closed ) );
        }
    }

    void FrameGraphExecutor::recordViewsInOrder( IRHIDevice& device )
    {
        submitPrepass();
        // 이어지는 뷰들은 리스트 하나에 차례로 기록하고 한 번 낸다 — 리스트를 뷰마다 두면 열기 · 닫기 · 제출이 뷰 수만큼 든다.
        IRHICommandList* const pCmd = beginSerialViewList( device );
        if ( pCmd == nullptr )
            return;
        if ( _listExtraRecord.empty() )
            _listExtraRecord.push_back( make_unique<ViewRecord>() );
        ViewRecord& record = *_listExtraRecord[0]; // 이어 기록하므로 칸 하나를 뷰마다 다시 쓴다
        for ( FrameViewTarget* const pView : _listScratchView )
        {
            prepareExtraViewRecord( record, *pView );
            const uint32                          firstSlot = _state._engineCbRing.getAllocatedSlotCount();
            const IRHIDevice::ScopedPassRecording recordingScope{ device };
            SW_PROFILE_SCOPE( "RT.View.record" ); // 패스 몸통(`RT.Pass.execute`)과의 차이가 배리어 · 패스 문맥 복사다
            if ( _state._graph.execute( record._graphContext, pCmd ) == false )
                SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.RenderGraphCouldNot", "Render graph could not run for an extra view (cycle or compile failure)" );
            transitionViewOutputToRead( *pView, *pCmd );
            measureConstantSlots( *pView, firstSlot );
        }
        device.executeCommandList( pCmd->closeCommandList() );
    }

    void FrameGraphExecutor::measureConstantSlots( FrameViewTarget& view, uint32 firstSlot ) const
    {
        // 한 칸도 받지 않은 뷰도 잰 것이다(0 은 "재지 않음") — 다음 프레임부터 병렬로 기록한다.
        view._constantSlotCount = MathUtil::max( view._constantSlotCount, MathUtil::max( _state._engineCbRing.getAllocatedSlotCount() - firstSlot, 1u ) );
    }

    void FrameGraphExecutor::transitionViewOutputToRead( const FrameViewTarget& view, IRHICommandList& cmd )
    {
        // 렌더 텍스처는 이어서 주 시점의 머티리얼이, 호스트 타깃은 에디터 UI 가 읽는다 — 읽기 상태로 돌려 둔다(DX11 은 RTV 슬롯에서 뗀다).
        if ( view._output._type == RenderViewOutputType::RenderTexture && view._output._pTexture != nullptr )
            cmd.transitionTextureToShaderRead( view._output._pTexture->getHandle() );
        else if ( view._output._type == RenderViewOutputType::ViewportTarget && view._output._viewportTarget != nullptr )
            cmd.transitionTextureToShaderRead( view._output._viewportTarget );
    }

    IRHICommandList* FrameGraphExecutor::beginSerialViewList( IRHIDevice& device )
    {
        if ( _serialViewCommandList == nullptr )
            _serialViewCommandList = device.createCommandList();
        if ( _serialViewCommandList != nullptr )
            _serialViewCommandList->beginCommandList();
        return _serialViewCommandList.get();
    }

    bool FrameGraphExecutor::ensureShadowCacheLayer( const FrameViewTarget& view )
    {
        // 그림자 캐시 층은 기록 전에 만든다 — 패스 기록(병렬 구간) 안에서 텍스처를 등록하면 자원 표를 바꿔 디바이스가 멈춘다(`requireRegistryMutableNow`).
        // 아틀라스는 점광 · 스폿 그림자 패스(깊이 첨부가 LocalShadowMap 역할)의 깊이 첨부다(첨부 풀이 이미 잡았다). 같은 형식 · 크기면 아무것도 하지 않는다.
        ShadowCache& cache = _state._shadowCache;
        if ( cache.usesCacheLayer() == false || view._settings._bShadows != SW_TRUE )
            return false;
        const RenderGraphPassDesc* const pLocalShadowPass = _pipelineResource.findShadowPassByDepthRole( EngineTextureRole::LocalShadowMap );
        if ( isPassEnabledInView( view, pLocalShadowPass ) == false )
            return false;
        const TransientAttachmentPool::Attachment& atlas = view._transientPool.find( pLocalShadowPass->_depthAttachment );
        return atlas._texture != nullptr && cache.ensureLayer( _pDevice, atlas._format, atlas._width ); // 실패하면 패스가 층 없음을 보고 캐시 없이 다 그린다
    }

    bool FrameGraphExecutor::executeMainGraph( IRHIDevice* pDevice )
    {
        FrameViewTarget&    view   = _state.getMainView();
        ViewRecord&         record = prepareMainViewRecord();
        EngineConstantRing& ring   = _state._engineCbRing;
        ring.reserveForRecording( view._constantSlotCount );
        const uint32                          firstSlot = ring.getAllocatedSlotCount();
        const IRHIDevice::ScopedPassRecording recordingScope{ *pDevice };
        // 병렬 기록이 가능하면(백엔드 capability, TaskSubsystem, 나눌 만큼 컴파일된 그래프) 실행 차례를 조각으로 나눠 여러 리스트로 기록한다.
        // 첫 프레임처럼 그래프가 아직 컴파일되지 않았으면(getCompiledPassCount() 가 0 이면) 직렬 경로로 간다.
        // 상수 슬롯 수를 아직 재지 않았어도 직렬이다 — 병렬 기록은 슬롯을 늘릴 수 없어 잰 수의 두 배를 미리 붙여 두고 그린다(`EngineConstantRing::reserveForRecording`).
        const bool bCanRunParallel = _state._pTaskManager != nullptr &&
                                     pDevice->getCapabilities()._bParallelCommandRecording != SW_FALSE &&
                                     _state._graph.getCompiledPassCount() > 1 && view._constantSlotCount > 0;
        bool       bOk             = false;
        if ( bCanRunParallel )
        {
            bOk = _state._graph.executeParallel( record._graphContext, *_state._pTaskManager, *pDevice, ClockReference::realTime(), makePrepassJob() );
        }
        else
        {
            submitPrepass();
            // 직렬 경로도 그래프가 추론한 배리어를 쓰고, 그래프가 패스 문맥에 이 리스트를 싣는다(`RenderGraph::execute` — 병렬과 같은 `recordPassBody`).
            IRHICommandList* const pMainCommand = beginSerialViewList( *pDevice );
            if ( pMainCommand == nullptr )
                return false;
            bOk = _state._graph.execute( record._graphContext, pMainCommand );
            pDevice->executeCommandList( pMainCommand->closeCommandList() );
        }
        measureConstantSlots( view, firstSlot );
        return bOk;
    }

    bool FrameGraphExecutor::executeMainGraphWithViews( IRHIDevice& device )
    {
        // 주 시점을 마지막에 준비한다 — 조각은 그래프의 고른 계획 · 들인 자원을 그대로 읽고, 앞서 준비한 뷰는 제 사본(`RenderGraph::PreparedRun`)을 쥐었다.
        const size_t viewCount = _listScratchView.size();
        ViewRecord&  record    = prepareMainViewRecord();
        const bool   bOk       = _state._graph.prepareParallel( record._graphContext, *_state._pTaskManager, device, _listScratchRecordTask );
        if ( bOk )
            _listScratchView.push_back( record._pView ); // 상수 슬롯 예약 · 재기를 함께 한다
        recordTasksOnWorkers( device );
        // 주 시점이 뷰의 출력을 읽고 그래프의 일시 버퍼를 나눠 쓴다 — 제출 차례가 GPU 차례다.
        submitViewRuns( device, viewCount );
        if ( bOk )
            _state._graph.submitParallel( record._graphContext, device );
        return bOk;
    }

    FrameGraphExecutor::ViewRecord& FrameGraphExecutor::prepareMainViewRecord()
    {
        ViewRecord& record = *_pMainRecord;
        record._pView      = &_state.getMainView();
        record._pSeed      = &_state._frameContext;
        beginViewRecord( record );
        return record;
    }

    void FrameGraphExecutor::prepareExtraViewRecord( ViewRecord& record, FrameViewTarget& view )
    {
        SW_PROFILE_SCOPE( "RT.View.prepare" ); // 시드 복사 · 덮어쓰기, 뷰 자원 등록, 실행 계획 고르기(뷰마다)
        // 주 시점의 시드에서 출발해 이 뷰의 것(뷰-투영 · 풀 크기 · 플래그 · 컬링 칸 · 방향광 그림자)만 덮어쓴다. 라이트 목록과 점광 · 스폿 그림자는 프레임 공통이다.
        FramePassContext& seed = record._extraSeed;
        seed                   = _state._frameContext;
        seed._pView            = &view;
        seed._pViewCbTable     = &record._viewCbTable;
        applyViewProjection( seed, view, view._cullInput._viewProj );
        applyViewEngineConstants( seed, view );
        applyViewShadowConstants( seed, view._shadow );
        seed._cullViewIndex = view._cullSlot;
        record._pView       = &view;
        record._pSeed       = &seed;
        beginViewRecord( record );
    }

    void FrameGraphExecutor::beginViewRecord( ViewRecord& record )
    {
        record._pGraph                  = &_state._graph;
        record._graphContext._pUserData = &record;
        record._viewCbTable.reset(); // 이 뷰의 첫 패스가 제 ViewCB(뷰-투영 · 카메라 후처리)를 올린다
        // 패스 컨텍스트 칸은 기록 전에 맞춘다. 기록 중에 늘리면 워커끼리 경합한다. XML 패스 + 모듈 확장 패스(칸 = 그래프 패스 번호)다.
        record._passContextSlots.ensureCount( _pipelineResource.getDesc()._listPass.size() + _extensionHost.getPasses().size() );
        record._pView->_transientPool.resetCleared();
        registerViewResources( record );
        preparePassCapture( *record._pView );
    }

    bool FrameGraphExecutor::shouldDrawBatchInPass( const MaterialPassFilter& filter, const GPUMeshBatch& batch, const GPUMeshBatchBinding& binding ) const
    {
        // 변형 풀이 받지 못한 메시(상한 초과 · 버퍼 실패)는 어느 패스에서도 그리지 않는다 — 바인드 · 레스트 포즈로 대신 그리지 않는다(풀이 오류를 남겼다).
        if ( binding._bDeformRefused != SW_FALSE )
            return false;
        if ( filter.isEmpty() )
            return true;
        const GPUShaderPermutation* pPermutation =
            ( batch._shaderPermutation == kInvalidShaderPermutation ) ? nullptr : _state._gpuScene.findShaderPermutation( batch._shaderPermutation );
        return filter.shouldDraw( pPermutation != nullptr ? &pPermutation->_listDefine : nullptr );
    }

    bool FrameGraphExecutor::shouldDrawHighlightBatch( uint8 passHighlightStyles, const GPUMeshBatch& batch )
    {
        return passHighlightStyles == 0u || ( batch._highlightStyleMask & passHighlightStyles ) != 0u;
    }

    float32 FrameGraphExecutor::computeTextureMipBias( uint32 renderHeight, uint32 outputHeight )
    {
        const bool bNoScale = renderHeight == 0 || outputHeight == 0 || renderHeight == outputHeight;
        if ( bNoScale )
            return 0.0f;
        return MathUtil::log2( static_cast<float32>( renderHeight ) / static_cast<float32>( outputHeight ) );
    }

    void FrameGraphExecutor::applyViewShadowConstants( FramePassContext& context, const ViewShadowData& shadow ) const
    {
        const EngineConstantNames& names = EngineConstantNames::getBuiltin();
        context._passValues.setMatrix( names.get( EngineConstant::LightViewProj ), shadow._lightViewProj );
        // 그림자 패스는 루트 상수 행렬로 투영한다(binding.hlsli View::getViewProjection) — 타일을 그리지 않는 그리기는 기준 볼륨 그대로다.
        context._drawRoot._matrix = shadow._lightViewProj;
        context._passValues.setFloat4( names.get( EngineConstant::ShadowParams ), shadow._shadowParams );
        context._passValues.setFloat4( names.get( EngineConstant::ShadowCascadeLayout ), shadow._cascadeLayout );
        for ( uint32 cascadeIndex = 0; cascadeIndex < shaderslot::kShadowCascadeMax; ++cascadeIndex )
        {
            context._passValues.setFloat4( names.get( EngineConstant::ShadowCascade0, cascadeIndex ), shadow._arrCascade[cascadeIndex] );
        }
        context._passValues.setFloat4( names.get( EngineConstant::ShadowFilter ), ShadowFilter::makeShaderParams( static_cast<ShadowFilterMode>( _state._settings._shadowFilter ), shadow._directionalPenumbraScale,
                                                                                                                  ShadowFilter::computeDepthRange( shadow._lightViewProj ) ) );
        // 접촉 그림자 채널은 프레임 공통이다(빛 목록이 프레임 공통이다) — 추가 뷰도 같은 값이다. 채널의 값은 목록 번호라 올라간 버퍼의 번호로 옮긴다
        // (상한을 넘은 프레임은 빛을 골라 줄여 번호가 당겨진다 — 빠진 빛의 채널은 빈 채널 -1).
        const float4& sourceLights                                            = _state._frameShadow._contactShadowLights;
        float32       arrChannel[FrameShadowData::kContactShadowChannelCount] = { sourceLights._x, sourceLights._y, sourceLights._z, sourceLights._w };
        for ( float32& channel : arrChannel )
        {
            if ( channel < 0.0f )
                continue;
            const uint32 uploaded = _state._lightBuffer.findUploadedLightIndex( MathUtil::roundToInt<uint32>( channel ) );
            channel               = uploaded == constant::InvalidIndex::kUint32 ? -1.0f : static_cast<float32>( uploaded );
        }
        context._passValues.setFloat4( names.get( EngineConstant::ContactShadowLights ), float4{ arrChannel[0], arrChannel[1], arrChannel[2], arrChannel[3] } );
    }

    void FrameGraphExecutor::applyViewEngineConstants( FramePassContext& context, FrameViewTarget& view )
    {
        // 화면 텍셀 크기는 지금 그리는 뷰의 풀 크기다(뷰마다 해상도가 다르다).
        const TransientAttachmentPool& pool     = view._transientPool;
        const float32                  outlineY = pool.getWidth() > 0 ? ( 1.0f / static_cast<float32>( pool.getWidth() ) ) : FrameGraphExecutorInternal::kFallbackTexelSize;
        const float32                  outlineZ = pool.getHeight() > 0 ? ( 1.0f / static_cast<float32>( pool.getHeight() ) ) : FrameGraphExecutorInternal::kFallbackTexelSize;
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::OutlineParams ), float4{ FrameGraphExecutorInternal::kOutlineThickness, outlineY, outlineZ, 0.0f } );
        // 원본 텍셀의 기본값은 프레임 텍셀이다. 원본 역할 입력을 바인딩하는 패스가 그 첨부의 실제 크기로 덮는다(registerPassTexture).
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SourceTexel ),
                                       float4{ outlineY, outlineZ, static_cast<float32>( pool.getWidth() ), static_cast<float32>( pool.getHeight() ) } );
        // 뷰 사각형 — 풀은 최대 크기 그대로이고 자동 렌더 배율은 이 사각형만 줄인다(`FrameViewTarget::updateViewRect`). 배율 1 이면 셰이더의 UV 변환이 값을 바꾸지 않는다.
        const ViewRectConstants viewRect = ViewRectConstants::make( view._rect._width, view._rect._height, pool.getWidth(), pool.getHeight(), view._previousRectScale );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::ViewRectScale ), viewRect._scale );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::ViewRectSize ), viewRect._size );
        // 출력 해상도 공간(TAA 뒤) — 사각형 배율은 렌더 공간과 같고 크기만 다르다(`FrameViewTarget::updateViewRect`). 업스케일하지 않으면 위 값과 같다.
        const ViewRectConstants outputRect = ViewRectConstants::make( view._outputRect._width, view._outputRect._height, pool.getOutputWidth(), pool.getOutputHeight(), view._previousRectScale );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::OutputRectSize ), outputRect._size );
        const float32 renderToOutput = pool.getOutputWidth() > 0 ? static_cast<float32>( pool.getWidth() ) / static_cast<float32>( pool.getOutputWidth() ) : 1.0f;
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::TemporalUpscale ), float4{ pool.hasTemporalUpscale() ? 1.0f : 0.0f, renderToOutput, 0.0f, 0.0f } );
        // 카메라별 후처리 값(PostProcessSettings)도 뷰마다다. 중립 값(노출 0, 배율 1, 비네트 · 레터박스 0)이면 셰이더 결과가 전역 값과 같다.
        const PostProcessSettings& post = view._settings._postProcess;
        float4                     bloomParams{ kDefaultBloomParams };
        bloomParams._x = MathUtil::max( 0.0f, post._bloomThreshold );
        // 블룸을 끈 뷰는 세기 0 이다 — 합친 후처리 체인(post_chain.hlsl)은 패스가 빠져도 셰이더에 남아, 세기 0 이면 블룸을 건너뛴다.
        bloomParams._y *= view._settings.usesBloom() ? MathUtil::max( 0.0f, post._bloomScale ) : 0.0f;
        bloomParams._w = MathUtil::clamp( post._bloomScatter, 0.0f, 1.0f );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::BloomParams ), bloomParams );
        // 노출 배율 = 보정 2^EV × (자동 노출을 재지 않는 카메라의 고정 노출 2^-EV). 측정하는 카메라는 셰이더가 이번 EV(`g_AutoExposureIndex`)를 더 곱한다.
        float32 exposureScale = MathUtil::pow( 2.0f, post._exposureCompensation );
        // 적응 시계는 패킷의 게임 시계다(멈춘 게임은 적응도 멈춘다 — 언리얼 눈 적응의 월드 델타). 벽시계면 고정 프레임 시간 실행에서 같은 프레임이 다른 노출이 된다.
        _autoExposure.prepareAutoExposure( view, _state._gpuScene.getVertexAnimationTime(), exposureScale );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::CameraGrade ), float4{ exposureScale, MathUtil::max( 0.0f, post._saturation ), MathUtil::max( 0.0f, post._contrast ),
                                                                                                                     MathUtil::saturate( post._vignetteIntensity ) } );
        const float32 viewAspect = pool.getHeight() > 0 ? static_cast<float32>( pool.getWidth() ) / static_cast<float32>( pool.getHeight() ) : 0.0f;
        // 색각 보정은 화면 · 호스트 출력 뷰만 건다. 렌더 텍스처는 주 화면에 그려진 뒤 그 뷰의 톤맵에서 보정된다(두 번 걸지 않는다).
        const bool    bScreenOutput   = view._output._pTexture == nullptr;
        const float32 colorVisionMode = bScreenOutput ? static_cast<float32>( _state._canvasRenderer.getFrame()._colorVisionMode ) : 0.0f;
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::CameraFrame ), float4{ MathUtil::max( 0.0f, post._letterboxAspectRatio ), viewAspect, colorVisionMode, 0.0f } );
        // 카메라 가림 구멍(binding.hlsli Appearance::computeHoleMask) — 뷰마다다. 구멍을 걸지 않은 카메라는 반지름 0 이라 구멍 방식 메시를 버리지 않는다.
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::CameraOcclusionHole ), view._settings._occlusionHole );
        // 톤 곡선 어깨는 SDR 이 1 이다. HDR 출력의 장면 출력 RT 에 그리는 뷰(화면 출력이고 주 출력이 호스트 RT 가 아닌 뷰)만 늘린다(display_encode.hlsli).
        const bool    bHDRSceneView = bScreenOutput && _state._outputRenderTarget == nullptr && _displayEncode.isActive();
        const float32 toneShoulder  = bHDRSceneView ? _displayEncode.getToneShoulder() : 1.0f;
        // y 는 톤 곡선 번호(ToneCurve 값 그대로, display_encode.hlsli kToneCurve*), z 는 선형 렌더 텍스처 뷰(1)다. 공간은 텍스처가 알린 값 하나를 쓴다 — UI 가 같은 값으로 다시
        // 부호화할지 정한다(`Texture2D::isSampledLinear`). 머티리얼이 렌더 텍스처를 선형으로 샘플하므로 카메라 렌더 텍스처는 `Linear` 로 알린다(`FrameRenderer`).
        const bool bLinearOutput = bScreenOutput == false && view._output._pTexture->getRenderTargetColorSpace() == RenderTargetColorSpace::Linear;
        // w 는 보기 모드가 고른 화면 버퍼다(RenderViewScreenBuffer 값 그대로, post_grade.hlsli CameraGrade::applyScreenBuffer). 톤맵하는 패스가 출력 대신 그 버퍼를 낸다.
        const float32 screenBuffer = static_cast<float32>( RenderViewModeInfo::find( view._settings._viewMode )._screenBuffer );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::DisplayOutput ),
                                       float4{ toneShoulder, static_cast<float32>( post._toneCurve ), bLinearOutput ? 1.0f : 0.0f, screenBuffer } );
        // 컬러 그레이딩(post_grade.hlsli) — 화이트 밸런스 · 범위 보정 · LUT. LUT 는 세기가 있는 후처리 뷰만 묻는다(안 쓰는 경로를 읽지 않는다). 띠 모양이 아니면 데이터 오류라 걸지 않는다.
        // 겹친 볼륨의 둘째 LUT(무게 _colorGradingLUTBlendWeight)도 같은 규칙으로 묻는다. 읽히지 않은 쪽은 항등 LUT 로 보고 남은 쪽의 무게만 세기에 곱한다(PostGradeConstants::make).
        const bool bWantsLUT = view._settings.usesPostProcess() && post._colorGradingLUTIntensity > 0.0f;
        // LUT 곡선은 LUT 가 곡선이다. 없으면 화면이 Reinhard 로 나가므로 데이터 오류로 알린다(읽는 중인 LUT 는 경로가 있으니 알리지 않는다).
        const bool bToneLUT      = post._toneCurve == ToneCurve::LUT;
        const bool bToneLUTDrawn = bToneLUT && view._settings.usesPostProcess();
        const bool bLUTMissing   = post._colorGradingLUT.isSet() == false || post._colorGradingLUTIntensity <= 0.0f;
        if ( bToneLUTDrawn && bLUTMissing )
            SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.ToneCurveLUTMissing", "Tone curve LUT needs a colour grading LUT with intensity above 0 - bake one with 'py -3 -m Scripts bake-tone-lut'" );
        // 톤 LUT(선형 출력, sRGB 텍스처로 풀어 선형 보간)와 그레이딩 LUT(신호 → 신호, 선형 텍스처)는 같은 띠라도 읽는 공간이 달라 곡선과 텍스처의 sRGB 여부가 맞아야 건다.
        const auto findLUT = [this, bToneLUT]( const DataPath& path ) -> const Texture2D*
        {
            const Texture2D* pFound = path.isSet() ? _state._pathTextures.requestReady( path, "colour grading LUT" ) : nullptr;
            if ( pFound != nullptr && PostGradeConstants::isLUTStrip( pFound->getWidth(), pFound->getHeight() ) == false )
            {
                SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.ColorGradingLUTShape", "Colour grading LUT '%#' is %#x%# - it must be an N*N wide, N tall strip (e.g. 256x16); the LUT is left out",
                                      path.c_str(), pFound->getWidth(), pFound->getHeight() );
                return nullptr;
            }
            if ( pFound != nullptr && RHIFormatInfo::isSRGB( pFound->getFormat() ) != bToneLUT )
            {
                SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.ColorGradingLUTSpace",
                                      "LUT '%#' is %# but the tone curve is %# - tone curve LUTs are sRGB textures named lut_tone_*, grading LUTs are linear lut_*; the LUT is left out", path.c_str(),
                                      RHIFormatInfo::isSRGB( pFound->getFormat() ) ? "an sRGB texture" : "a linear texture", bToneLUT ? "LUT" : "not LUT" );
                return nullptr;
            }
            return pFound;
        };
        const Texture2D* pLUT      = bWantsLUT ? findLUT( post._colorGradingLUT ) : nullptr;
        const Texture2D* pBlendLUT = bWantsLUT && post._colorGradingLUTBlendWeight > 0.0f ? findLUT( post._colorGradingLUTBlend ) : nullptr;
        float32          lutWeight = 1.0f - MathUtil::saturate( post._colorGradingLUTBlendWeight ); // 첫 LUT 의 무게 — 둘째가 나머지
        if ( pLUT == nullptr && pBlendLUT != nullptr )
        {
            pLUT      = pBlendLUT; // 첫 LUT 가 없으면(항등) 둘째를 첫 칸에 건다
            pBlendLUT = nullptr;
            lutWeight = 1.0f - lutWeight;
        }
        view._postProcess._pColorGradingLUT      = pLUT;
        view._postProcess._pColorGradingLUTBlend = pBlendLUT;
        const PostGradeConstants grade           = PostGradeConstants::make( post, pLUT != nullptr ? pLUT->getHeight() : 0u, pBlendLUT != nullptr ? pBlendLUT->getHeight() : 0u, lutWeight );
        static_assert( EngineConstantInfo::getRunLength( EngineConstant::GradeWhiteBalance0, EngineConstant::GradeWhiteBalance2 ) == SW_COUNT_OF( grade._arrWhiteBalance ),
                       "화이트 밸런스 상수 이름 수가 상수 배치와 다르다" );
        for ( uint32 row = 0; row < SW_COUNT_OF( grade._arrWhiteBalance ); ++row )
        {
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::GradeWhiteBalance0, row ), grade._arrWhiteBalance[row] );
        }
        static_assert( EngineConstantInfo::getRunLength( EngineConstant::GradeShadowsSaturation, EngineConstant::GradeHighlightsOffset ) == SW_COUNT_OF( grade._arrRange ),
                       "그레이딩 범위 상수 이름 수가 상수 배치와 다르다" );
        for ( uint32 index = 0; index < SW_COUNT_OF( grade._arrRange ); ++index )
        {
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::GradeShadowsSaturation, index ), grade._arrRange[index] );
        }
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::GradeParams ), grade._params );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::GradeLUT ), grade._lut );
        // 렌즈 · 필름(post_grade.hlsli) — 모두 0 이면 셰이더가 원본을 다시 읽지 않는다. 범위는 칸의 Min · Max 와 같게 자른다(데이터 오류가 화면 밖을 읽지 않게).
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::LensParams ), float4{ MathUtil::max( 0.0f, post._chromaticAberrationIntensity ), MathUtil::saturate( post._chromaticAberrationStart ),
                                                                                                                    MathUtil::clamp( post._lensDistortion, -1.0f, 1.0f ), MathUtil::max( 0.0f, post._sharpen ) } );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::GrainParams ), float4{ MathUtil::saturate( post._filmGrainIntensity ), MathUtil::max( 1.0f, post._filmGrainSize ), 0.0f, 0.0f } );
        // 블룸 렌즈(post_bloom.hlsli) — 먼지 마스크는 세기가 있는 블룸 뷰만 묻고, 읽힌 마스크가 없으면 세기를 0 으로 보낸다(셰이더가 읽지 않는다).
        const bool       bWantsDirt       = view._settings.usesBloom() && post._bloomDirtMaskIntensity > 0.0f;
        const Texture2D* pDirt            = bWantsDirt ? _state._pathTextures.requestReady( post._bloomDirtMask, "bloom dirt mask" ) : nullptr;
        view._postProcess._pBloomDirtMask = pDirt;
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::BloomLens ), float4{ pDirt != nullptr ? post._bloomDirtMaskIntensity : 0.0f, MathUtil::max( 0.0f, post._lensFlareIntensity ),
                                                                                                                   MathUtil::saturate( post._lensFlareGhostSpacing ), MathUtil::saturate( post._lensFlareHaloWidth ) } );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::FlareTint ), float4{ post._lensFlareTint._x, post._lensFlareTint._y, post._lensFlareTint._z, MathUtil::max( 0.0f, post._lensFlareThreshold ) } );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SSRParams ), float4{ MathUtil::saturate( post._screenSpaceReflectionIntensity ), MathUtil::max( 0.0f, post._screenSpaceReflectionMaxDistance ),
                                                                                                                   MathUtil::max( 0.0f, post._screenSpaceReflectionThickness ),
                                                                                                                   MathUtil::saturate( post._screenSpaceReflectionMaxRoughness ) } );
        // 피사계 심도(depth_of_field.hlsl) — 얇은 렌즈의 착란원. 지름 / 센서 높이 = 센서 높이 · s² / ( 4 · N · 초점 거리 ) · |1 - 초점 거리 / 깊이|
        // (s = 1 / tan( fovY / 2 ) 라 초점 길이 = 센서 높이 · s / 2, 구경 = 초점 길이 / N, 초점 길이가 초점 거리보다 훨씬 짧다고 본다). y 는 그 반지름을 화면 높이 px 로 바꾼 배율이다.
        // 조리개 0(핀홀) · 직교 · 후처리를 끈 뷰는 패스를 기록하지 않는다(applyViewPassSelection). 그때는 배율을 0 으로 두고 w 도 0 이다(셰이더는 w 를 읽지 않는다).
        const DepthOfFieldSettings& lens          = view._settings._depthOfField;
        const float32               scaleY        = view._settings._projectionScaleY;
        const bool                  bDepthOfField = view._settings.usesPostProcess() && lens.hasDepthOfField() && scaleY > 0.0f;
        float32                     cocScale      = 0.0f;
        if ( bDepthOfField )
        {
            const float32 sensorHeightMeters = lens._sensorHeight / kMillimetersPerMeter;
            // 반지름은 피사계 심도 패스가 그리는 해상도 공간의 px 다(디퍼드는 TAA 뒤라 출력 공간 — 시간 업스케일이면 렌더보다 크다).
            const uint32 passHeight = pool.getExtent( findPassResolutionSpace( "DepthOfField" ), false );
            cocScale                = 0.5f * static_cast<float32>( passHeight ) * sensorHeightMeters * scaleY * scaleY / ( FrameGraphExecutorInternal::kCocDiameterDivisor * lens._aperture * lens._focusDistance );
        }
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::CameraLens ),
                                       float4{ lens._focusDistance, cocScale, kMaxDepthOfFieldRadiusPixels, bDepthOfField ? 1.0f : 0.0f } );
        // 패스 플래그: 비트는 binding_slots.h 의 SW_PASS_FLAG_*(C++ 는 shaderslot::PassFlag)가 기준이다. 후처리는 뷰마다 끌 수 있다(CCTV).
        const bool           bNativeBindless = _pDevice != nullptr && _pDevice->supportsNativeBindlessSampling();
        shaderslot::PassFlag flags           = bNativeBindless ? shaderslot::PassFlag::NativeBindless : shaderslot::PassFlag::None;
        if ( view._settings.usesPostProcess() == false )
            flags = EnumUtil::setFlag( flags, shaderslot::PassFlag::SkipPost );
        if ( view._settings.usesTonemap() == false )
            flags = EnumUtil::setFlag( flags, shaderslot::PassFlag::SkipTonemap );
        if ( view._settings._upscaleZoom > 0 )
            flags = EnumUtil::setFlag( flags, shaderslot::PassFlag::PointUpscale );
        // 픽셀 퍼펙트 뷰는 FXAA 가 원본 픽셀 경계를 번지게 해 걸지 않는다.
        if ( _state._settings.resolveAntiAliasing( _pipelineResource.findTemporalJitterPass() != nullptr ) == AntiAliasingMethod::FXAA && view._settings._upscaleZoom == 0 )
            flags = EnumUtil::setFlag( flags, shaderslot::PassFlag::FXAA );
        context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::Flags ), static_cast<uint32>( flags ) );
    }

    RenderResolutionSpace FrameGraphExecutor::findPassResolutionSpace( const hashed_string& type ) const
    {
        // 종류 칸 조회다(부르는 DepthOfField 는 한 번만 두는 종류). 뷰마다 패스 목록을 훑지 않는다.
        const RenderGraphPassDesc* pPass = _pipelineResource.findUniquePass( type );
        if ( pPass == nullptr || pPass->_listResolvedColorOutput.empty() )
            return RenderResolutionSpace::Render;
        const optional<uint32> declaredIndex = pPass->_listResolvedColorOutput[0]._declaredIndex; // 로드 때 정한 선언 번호라 이름을 찾지 않는다
        return declaredIndex.has_value() ? _pipelineResource.getDesc()._listAttachment[*declaredIndex]._resolutionSpace : RenderResolutionSpace::Render;
    }

    void FrameGraphExecutor::applyViewProjection( FramePassContext& context, FrameViewTarget& view, const float4x4& viewProj )
    {
        // 지터 패스(`_bTemporalJitter` — TAA)가 도는 뷰만 서브픽셀 지터를 래스터 행렬에 싣는다(언리얼 TAA · 유니티 URP/HDRP · Godot 의 Halton 지터). 지터 든 행렬은 이 함수 안에만 있다 —
        // 컬링 · 지난 뷰-투영(속도 기준)은 받은 @p viewProj(지터 없음)를 쓰고, 화면 속도는 셰이더가 `g_TemporalJitter` 를 빼서 물체 · 카메라 움직임만 남긴다.
        const TransientAttachmentPool& pool = view._transientPool;
        // 기록을 버리는 프레임(처음 · 컷 · 건너뛴 프레임 뒤)은 이번 원본만 남으므로 지터하지 않는다 — 한 장짜리 그림이 흔들리기만 한다.
        const RenderGraphPassDesc* pJitterPass    = _pipelineResource.findTemporalJitterPass();
        const FrameViewHistory*    pJitterHistory = pJitterPass != nullptr ? findPassHistory( view, *pJitterPass ) : nullptr;
        const bool                 bJitter        = pJitterHistory != nullptr && pJitterHistory->isWritten() && pJitterHistory->isReset() == false;
        // 주 시점의 기록 첨부(TAA · 볼륨 구름 · 볼륨 안개)가 새로 시작하면 렌더러의 지터 위상도 첫 표본부터다. 그 전에 흐른 프레임 수(앞 씬 · 대기)가 그림을 바꾸지 않는다.
        // 쉬던 패스가 다시 도는 프레임도 기록을 버리므로 여기에 든다. 기록 첨부가 쌓이지 않는 주 시점은 원점을 옮기지 않는다(옮기면 추가 뷰의 지터가 한 표본에 묶인다).
        // 추가 뷰는 원점을 옮기지 않고 같은 위상을 따른다. 늦게 생긴 뷰도 주 시점과 같은 프레임에 바퀴 처음에 닿아 사진 앞 정착이 모두를 함께 기다릴 수 있다.
        if ( &view == &_state.getMainView() && view.hasRestartedAttachmentHistory() )
            _state._temporalJitter.restart();
        // 지터는 렌더 공간 픽셀이다. 시간 업스케일이면 출력 픽셀마다 표본이 모이게 바퀴를 늘린다(`TemporalJitterSequence::computePhaseCount`).
        // 디더 문턱 오프셋도 이번 표본 번호로 정한다. TAA 가 없는 뷰는 0 이라 문턱이 고정이다.
        const uint32   sampleIndex = _state._temporalJitter.getSampleIndex( view.computeTemporalJitterPhaseCount() );
        const float32  ditherShift = bJitter ? TemporalJitterSequence::getDitherOffset( sampleIndex ) : 0.0f;
        const float2   ndcJitter   = bJitter ? TemporalJitterSequence::computeNdcOffset( sampleIndex, pool.getWidth(), pool.getHeight() ) : float2{};
        const float4x4 raster      = TemporalJitterSequence::applyToViewProjection( viewProj, ndcJitter );
        context._passValues.setMatrix( EngineConstantNames::getBuiltin().get( EngineConstant::ViewProj ), raster );
        // 역행렬은 여기서만 만든다. 디퍼드 조명이 깊이에서 월드 위치를 복원하는 데 쓰는데,
        // 뷰와 따로 채우면 언젠가 한쪽만 갱신되고, 그 증상은 "빛이 한 프레임 늦게 따라온다"이다. 깊이는 지터 든 행렬로 그렸으므로 역행렬도 그것이다.
        context._passValues.setMatrix( EngineConstantNames::getBuiltin().get( EngineConstant::InvViewProj ), raster.inverse() );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::TemporalJitter ), float4{ ndcJitter._x, ndcJitter._y, ditherShift, 0.0f } );
        // 줄여 그려 키우는 뷰는 텍스처를 출력 해상도만큼 선명하게 읽는다(배율 1 이면 0). 렌더 크기는 첨부 풀, 출력 크기는 뷰가 든다.
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::TextureMipBias ), float4{ FrameGraphExecutor::computeTextureMipBias( pool.getHeight(), view._output._height ), 0.0f, 0.0f, 0.0f } );
        // 컬링은 기록 시작 전에 도는데 그때는 상수 버퍼에서 도로 꺼낼 수 없다. 지금 그리는 뷰에 같은 값을 남긴다(지터 없는 것 — 절두체가 프레임마다 흔들리지 않는다).
        view._cullInput.setViewProjection( viewProj, _state._settings._bFreezeCulling != SW_FALSE );

        // 시간 누적 기록을 버릴지는 셋업이 뷰마다 프레임에 한 번 정했다(`beginViewHistory` — 처음 그리는 프레임과 컷). TAA · 모션 블러 · 자동 노출 · 가림 판정이
        // 모두 `_bHistoryReset` 하나를 본다 — 모션 블러는 지난 뷰-투영을 이번 것으로 둬 속도가 0 이다.
        context._passValues.setMatrix( EngineConstantNames::getBuiltin().get( EngineConstant::PreviousViewProj ), view._bHistoryReset == SW_TRUE ? viewProj : view._previousViewProj );
        view._previousViewProj = viewProj;
        const float3& eye      = view._cullInput._position;
        const float3& previous = view._bHistoryReset == SW_TRUE ? eye : view._previousViewPosition;
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::PreviousViewPosition ), float4{ previous._x, previous._y, previous._z, 0.0f } );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::ViewPosition ), float4{ eye._x, eye._y, eye._z, 0.0f } );
        view._previousViewPosition = eye;
    }

    void FrameGraphExecutor::allocatePassCb( FramePassContext& context )
    {
        // 슬롯 하나를 잡는다. `bindForDraw` 가 PassCB 를 올려야 할 때마다 부른다 — 받은 슬롯은 한 번만 쓰인다.
        // 링은 늘 칸을 준다(모자라면 직렬 기록은 늘리고 병렬 기록은 멈춘다 — `EngineConstantRing::allocate`). 그리기를 건너뛰는 길은 없다.
        // 그리기마다 바뀌는 값은 모두 루트 상수다. 패스 안에서 다시 잡는 것은 PassCB 배치가 다른 PSO 로 바꿔 그릴 때와 그림자 타일 묶음뿐이다.
        // ViewCB · FrameCB 슬롯은 뷰 · 프레임마다 한 번이라 따로 센다(RT.Bind.cbAcquires.View · .Frame — `ShaderParameterBinder::resolveSharedConstantBuffer`).
        ShaderParameterBinder::countConstantBufferAllocation( EngineConstantBuffer::Pass );
        const EngineConstantRing::Slot slot = _state._engineCbRing.allocate();
        context._passCb                     = slot._range;
        context._passCbIndex                = slot._index;
        // 값은 드로우 직전 ShaderParameterBinder::bindGraphics 가 리플렉션 오프셋으로 채운다
        // (context._passValues 에 이미 프레임 시드가 들어 있으므로 따로 먼저 올릴 필요가 없다).
    }

    bool FrameGraphExecutor::isAttachmentExtracted( const FrameViewTarget& view, const hashed_string& name ) const
    {
        // 찍는 뷰의 그림은 다음 프레임에 되읽는다(`FrameViewCapture`).
        const bool bCaptured  = view._captureSerial != 0;
        const bool bRequested = name == _state._extractedAttachment || name == _state._devSettings._extractedAttachment;
        if ( bCaptured || bRequested )
            return true;
        if ( _pDebugChecks != nullptr && _pDebugChecks->isNanCheckActive() )
            return true;
        const hashed_string& visualized = _state._devSettings._visualizedAttachment;
        return visualized.empty() == false && visualized == name;
    }

    RHIRenderPassStoreOp FrameGraphExecutor::resolveStoreOp( const FramePassContext& context, const hashed_string& name, RHIRenderPassStoreOp declared ) const
    {
        const RenderGraphPassDesc* const pPass       = context._pPassDesc;
        const bool                       bKeptByPass = pPass == nullptr || pPass->canDiscardAttachment( name ) == false;
        if ( bKeptByPass || isPassCaptured( *context._pView, *pPass ) )
            return declared;
        if ( isAttachmentExtracted( *context._pView, name ) )
            return declared;
        SW_PROFILE_COUNT( "RT.Frame.discardedAttachments", 1 ); // 버리기로 연 첨부 수 — 앞 패스가 저장하기로 연 렌더 패스를 이으면 실제 끝 동작은 저장이다
        return RHIRenderPassStoreOp::DontCare;
    }

    hashed_string FrameGraphExecutor::resolvePresentSource( const FrameViewTarget& view ) const
    {
        // Present 의 SourceColor 입력이 원본이다(계약의 필수 입력 — 로드가 선언을 요구한다). 이름 후보로 "가장 나중 컬러" 를 짐작하지 않는다.
        // Present 는 파이프라인에 한 번이라 종류 칸(`findUniquePass`)이 바로 답한다 — 패스 목록을 프레임마다 훑지 않는다.
        const RenderGraphPassDesc* const pPresent = _pipelineResource.findUniquePass( "Present" );
        if ( pPresent == nullptr )
            return hashed_string{};
        for ( const RenderGraphPassDesc::ResolvedAttachment& input : pPresent->_listResolvedInput )
        {
            if ( input._role == EngineTextureRole::SourceColor && view._transientPool.findTexture( input._attachment ) != nullptr )
                return input._attachment;
        }
        return hashed_string{};
    }

    void FrameGraphExecutor::prepareVisualizedAttachment( const FrameViewTarget& view, IRHICommandList& cmd ) const
    {
        // 개발 보기 `gpu.show <첨부>` — Present 가 선언하지 않은 첨부를 읽는다. 앞 레벨이 쓴 첨부라 같은 레벨의 다른 패스가 그것을 쓰지 않는다(쓰기 사슬).
        const TransientAttachmentPool::Attachment* const pTarget = findVisualizedTarget( view );
        if ( pTarget == nullptr )
            return;
        if ( pTarget->_texture != nullptr && pTarget->isShaderReadable() ) // 메모리 없는 첨부 · 멀티샘플 첨부는 셰이더 읽기 상태가 없다(아래 등록이 알린다)
            cmd.transitionTextureToShaderRead( pTarget->_texture );
    }

    const TransientAttachmentPool::Attachment* FrameGraphExecutor::findVisualizedTarget( const FrameViewTarget& view ) const
    {
        // 주 시점만 바꾼다 — 추가 뷰(CCTV · 렌더 텍스처)는 제 원본을 그대로 낸다.
        const hashed_string& name = _state._devSettings._visualizedAttachment;
        if ( isExtraView( view ) || name.empty() )
            return nullptr;
        return &view._transientPool.find( name );
    }

    void FrameGraphExecutor::registerVisualizedAttachment( FramePassContext& context )
    {
        // 없는 이름이면 원본을 그대로 둔다(개발 명령이 이미 이름을 알렸다).
        const TransientAttachmentPool::Attachment* const pFound = findVisualizedTarget( *context._pView );
        if ( pFound == nullptr )
            return;
        const hashed_string&                       name   = _state._devSettings._visualizedAttachment;
        const TransientAttachmentPool::Attachment& target = *pFound;
        if ( target._texture == nullptr )
        {
            SW_LOG_WARNING_ONCE_ID( "FrameGraphExecutor.VisualizedAttachmentMissing", "gpu.show: attachment '%#' is not allocated in this view - showing the normal output", name.c_str() );
            return;
        }
        if ( target._bMemoryless != 0 )
        {
            // 언리얼 VisualizeTexture 도 메모리 없는 텍스처는 보여 주지 못한다 — 타일 메모리에만 있다.
            SW_LOG_WARNING_ONCE_ID( "FrameGraphExecutor.VisualizedAttachmentMemoryless", "gpu.show: attachment '%#' lives only in tile memory (memoryless) - showing the normal output", name.c_str() );
            return;
        }
        if ( target.isShaderReadable() == false )
        {
            SW_LOG_WARNING_ONCE_ID( "FrameGraphExecutor.VisualizedAttachmentMultisample", "gpu.show: 첨부 '%#' 는 멀티샘플이라 셰이더가 읽을 수 없다 - 보통 출력을 보인다(푼 첨부를 고른다)", name.c_str() );
            return;
        }
        registerPassTexture( context, EngineTextureRole::SourceColor, name );
    }

    bool FrameGraphExecutor::isPassCaptured( const FrameViewTarget& view, const RenderGraphPassDesc& pass ) const
    {
        const hashed_string& captured = _state._devSettings._capturedPass;
        if ( captured.empty() || _pDebugChecks == nullptr )
            return false;
        return isExtraView( view ) == false && pass._name == captured;
    }

    void FrameGraphExecutor::preparePassCapture( const FrameViewTarget& view )
    {
        const bool bNoChecks = _pDebugChecks == nullptr || _pDevice == nullptr;
        if ( bNoChecks || isExtraView( view ) )
            return;
        const RenderGraphPassDesc* const pCaptured = VectorUtil::findIf( _pipelineResource.getDesc()._listPass, [&]( const RenderGraphPassDesc& pass )
        { return isPassCaptured( view, pass ); } );
        _pDebugChecks->preparePassCapture( *_pDevice, _psoManager, isPassEnabledInView( view, pCaptured ) ? pCaptured : nullptr, view._transientPool );
    }

    void FrameGraphExecutor::scanPassOutputsForNan( IRHIDevice* pDevice )
    {
        const bool bNoChecks = _pDebugChecks == nullptr || pDevice == nullptr;
        if ( bNoChecks || _pDebugChecks->isNanCheckActive() == false )
            return;
        _pDebugChecks->recordNanCheck( *pDevice, _pipelineResource.getDesc()._listPass, _state.getMainView()._transientPool, _psoManager.getComputePSO( "NanCheck" ) );
    }

    bool FrameGraphExecutor::registerPassCallbacks()
    {
        const vector<RenderGraphPassDesc>& listPass = _pipelineResource.getDesc()._listPass;
        _state._graph.clear();
        // Swapchain 을 쓰는 마지막 패스다. 그래프는 같은 출력의 쓰기를 선언 순서로 연결한다(쓰기 사슬). 스크린샷 캡처를 백버퍼로 복사하는 일은 그 패스 끝에서 한다.
        _pLastSwapchainWriter = nullptr;
        for ( const RenderGraphPassDesc& pass : listPass )
        {
            if ( VectorUtil::contains( pass._listOutput, RenderGraphPassDesc::getSwapchainOutputName() ) )
                _pLastSwapchainWriter = &pass;
        }
        ViewGraphResource::declarePersistentResources( _state._graph );
        // 기록 첨부의 기록(`<첨부>History`)도 그래프보다 오래 산다 — 쓰는 패스가 끝에 복사하고 다음 프레임이 읽는다.
        for ( const RenderGraphPassDesc& pass : listPass )
        {
            for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
            {
                if ( output._historyResource.empty() == false )
                    _state._graph.declareResource( output._historyResource, RenderGraphResourceType::Persistent );
            }
        }

        // 모듈 확장 패스가 끼는 자리 — 단계마다 XML 패스 목록의 정해진 첫 자리 앞이다(없으면 끝). 선언 순서가 쓰기 사슬이라 같은 자리의 모듈 패스는 선언한 순서다.
        // 모듈 패스도 같은 그래프의 노드다 — 읽기 · 쓰기 선언이 같은 위상 정렬과 배리어 추론을 탄다. 패스 번호(`_payload`)는 XML 패스 뒤에 이어 붙인다.
        const uint32 passCount    = static_cast<uint32>( listPass.size() );
        const size_t anchorPre    = 0;
        const size_t anchorPost   = _pipelineResource.findPostProcessStart();
        size_t       anchorOutput = listPass.size();
        for ( size_t anchorIndex = 0; anchorIndex < listPass.size(); ++anchorIndex )
        {
            if ( anchorOutput == listPass.size() && RenderPassTypeInfo::find( listPass[anchorIndex]._type ).isOutputPass() )
                anchorOutput = anchorIndex;
        }
        auto addExtensionPasses = [this, passCount]( ExtensionInjectionPoint stage )
        {
            for ( uint32 moduleIndex = 0; moduleIndex < static_cast<uint32>( _extensionHost.getPasses().size() ); ++moduleIndex )
            {
                const ExtensionFramePass&  modulePass = _extensionHost.getPasses()[moduleIndex];
                const ExtensionPassParams& params     = *modulePass._pParams;
                if ( params._injectionPoint != stage )
                    continue;
                vector<RenderGraphResourceAccess> listExtensionAccess;
                for ( const ExtensionPassParams::Read& read : params._listRead )
                {
                    addAttachmentAccess( listExtensionAccess, read._attachment, RenderGraphAccess::ShaderRead );
                }
                for ( const hashed_string& write : params._listWrite )
                {
                    addAttachmentAccess( listExtensionAccess, write, RenderGraphAccess::RenderTarget );
                }
                // 깊이 첨부도 쓰기 선언이다(XML 패스와 같은 규칙 — 레벨 프롤로그가 첨부 전이를 낸다).
                if ( params._depthAttachment.empty() == false )
                    addAttachmentAccess( listExtensionAccess, params._depthAttachment, RenderGraphAccess::DepthWrite );
                _state._graph.addPass( modulePass._graphName, std::move( listExtensionAccess ),
                                       SW_DELEGATE_METHOD( RenderGraphPassExecuteFunction, &FrameGraphExecutor::onGraphPassExecute, this ), RHIQueueType::Graphics, passCount + moduleIndex );
            }
        };
        auto addModulePassesAt = [&]( size_t index )
        {
            if ( index == anchorPre )
                addExtensionPasses( ExtensionInjectionPoint::PreRenderView );
            if ( index == anchorPost )
                addExtensionPasses( ExtensionInjectionPoint::PrePostProcess );
            if ( index == anchorOutput )
                addExtensionPasses( ExtensionInjectionPoint::PostRenderView );
        };

        // 컴퓨트 구현(`_implementation="Compute"`)은 네이티브 bindless 에서만 돈다 — PSO 와 실행이 같은 판정을 본다(`FramePSOManager::createPassPSOs` · `prepareGenericFullscreenPass`).
        const bool                 bNativeBindless = _pDevice != nullptr && _pDevice->supportsNativeBindlessSampling();
        const RenderGraphPassDesc* pTonemapPass    = _pipelineResource.findTonemapPass();
        for ( uint32 index = 0; index < passCount; ++index )
        {
            addModulePassesAt( index );
            const RenderGraphPassDesc& pass = listPass[index];

            // 접근 판: 입력은 셰이더 읽기, 컬러 출력은 렌더 타깃, 깊이 첨부는 깊이 쓰기다(언리얼 RDG 의 RTV · DSVWrite). 한 첨부를 읽고 쓰는 패스는 쓰기 하나다(`addAttachmentAccess`).
            // 깊이 첨부도 그래프가 아는 접근이다. 깊이를 쓰지 않는 패스(투명)도 그것을 DSV 로 바인딩하므로 "첨부" 상태가 필요하다. 입력에만 적었어도
            // 여기서 쓰기로 적는다. 그래야 레벨 프롤로그가 첨부 전이(transitionTextureToRenderTarget)를 미리 내고, 앞 패스가 SRV 로 바인딩해 둔 깊이를
            // D3D11 이 해제하며(OMSetRenderTargets 해저드), 뒤에서 깊이를 읽는 패스가 다시 읽기 전이를 받는다(언리얼 RDG 의 깊이 첨부 접근).
            // 순서는 쓰기 사슬을 따른다. 이 패스보다 먼저 선언한 읽는 패스는 앞 버전을 읽고 이 패스 앞에 온다.
            // 컴퓨트로 쓰는 패스는 그 첨부를 UAV 로 선언한다. 패스 몸통이 전이하지 않고 레벨 콜백이 RW 텍스처 상태로 옮긴다(Compute 패스는 입력을 RW 텍스처로 읽기만 한다, UAV 읽기).
            // 앞 컴퓨트의 쓰기 뒤에 오는 UAV 접근은 레벨 콜백이 텍스처 UAV 배리어를 낸다(`RenderGraphBarrier::_bUAVBarrier`).
            // 첨부를 RW 로 만드는 쪽(`RenderGraphPassDesc::isUnorderedAccessAttachment`)과 같은 판정이다 — 둘이 갈리면 UAV 용도 없는 첨부를 RW 로 묶는다.
            const bool                        bComputeOutput = pass.usesUAVOutputs( bNativeBindless );
            const bool                        bRWInput       = pass.usesUAVInputs(); // 이름 바인딩은 셰이더 읽기 번호로 읽는다(`executeNamedComputePass`)
            vector<RenderGraphResourceAccess> listAccess;
            for ( const hashed_string& in : pass._listInput )
            {
                addAttachmentAccess( listAccess, in, bRWInput ? RenderGraphAccess::UnorderedAccessRead : RenderGraphAccess::ShaderRead );
            }
            for ( const hashed_string& outName : pass._listOutput )
            {
                const RenderGraphAccess colorAccess = bComputeOutput ? RenderGraphAccess::UnorderedAccess : RenderGraphAccess::RenderTarget;
                addAttachmentAccess( listAccess, outName, outName == pass._depthAttachment ? RenderGraphAccess::DepthWrite : colorAccess );
            }
            if ( pass._depthAttachment.empty() == false )
                addAttachmentAccess( listAccess, pass._depthAttachment, RenderGraphAccess::DepthWrite );
            appendEngineResourceAccesses( pass, &pass == pTonemapPass, listAccess );

            // 패스 번호(`_payload`)는 이 패스의 차례다 — 실행 콜백이 이름으로 서술을 다시 찾지 않는다. 이름이 겹치면 그래프가 뒤의 선언을 버린다(파이프라인 검사가 먼저 알린다).
            _state._graph.addPass( pass._name, std::move( listAccess ), SW_DELEGATE_METHOD( RenderGraphPassExecuteFunction, &FrameGraphExecutor::onGraphPassExecute, this ), RHIQueueType::Graphics,
                                   index );
            if ( RenderPassTypeInfo::find( pass._type ).overlapsAsyncCompute() )
                _state._graph.allowAsyncOverlap( pass._name );
            if ( pass._bSuspendRenderPass != SW_FALSE )
                _state._graph.keepListWithNextPass( pass._name );
        }

        addModulePassesAt( listPass.size() ); // 자리를 못 찾은 단계(출력 패스가 없는 파이프라인)는 끝에 붙는다
        _extensionHost.markBound();

        _state._graph.setLevelPrologue( SW_DELEGATE_METHOD( RenderGraphLevelPrologueFunction, &FrameGraphExecutor::onGraphLevelPrologue, this ) );

        if ( _state._graph.compile() == false )
        {
            SW_LOG_ERROR_ID( "FrameGraphExecutor.CallbackBindCompileFailed", "Callback bind compile failed" );
            return false;
        }
        rebuildTransientAliasPlan();
        return registerFramePassCallbacks();
    }

    void FrameGraphExecutor::appendEngineResourceAccesses( const RenderGraphPassDesc& pass, bool bTonemapPass, vector<RenderGraphResourceAccess>& inoutListAccess )
    {
        // 기록 첨부를 쓰는 패스는 그 기록을 복사 대상으로 쥔다(패스 끝의 `copyOutputHistories`) — 지난 기록을 읽는 것도 같은 패스라 다음 프레임 순서가 선다.
        for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
        {
            if ( output._historyResource.empty() == false )
                inoutListAccess.push_back( RenderGraphTextureCopyDestination{ output._historyResource } );
        }
        // 패스 종류가 스스로 쓰는 엔진 자원을 그 종류가 선언한다(XML 은 첨부만 적는다) — 패스 안 왕복(UAV ↔ 셰이더 읽기)은 쓰기로 선언한 자원만 `RenderGraphPassContext::transition` 으로 한다.
        // 자동 노출 — 톤맵하는 패스가 지난 칸을 읽고 이번 칸에 쓴 뒤 같은 패스가 읽는다.
        if ( bTonemapPass )
        {
            inoutListAccess.push_back( ViewGraphResource::getAutoExposureHistory() );
            inoutListAccess.push_back( ViewGraphResource::getAutoExposureTarget() );
        }
        // 그 밖의 엔진 자원은 종류 표가 고른다(`RenderPassTypeInfo::usesEngineResource`) — 종류마다 if 를 늘어놓지 않는다. 서술이 고르는 자원(그림자 캐시 층 · 후처리 자리 사본)은 `RenderGraphPassDesc::usesEngineResource` 가 본다.
        for ( const RenderPassEngineResource resource : EnumRange<RenderPassEngineResource>{} )
        {
            if ( pass.usesEngineResource( resource ) == false )
                continue;
            // 2 단계 가림의 뒤 단계는 장면 깊이를 깊이 쓰기로 선언한다(패스 안에서 복사 동안만 셰이더 읽기로 옮기고 되돌린다. 돌지 않는 프레임에는 전이가 없다).
            if ( resource == RenderPassEngineResource::SceneDepthAttachment )
                addAttachmentAccess( inoutListAccess, AttachmentNames::getBuiltin()._sceneDepth, RenderGraphAccess::DepthWrite );
            else
                inoutListAccess.push_back( ViewGraphResource::getEngineResource( resource ) );
        }
    }

    void FrameGraphExecutor::rebuildTransientAliasPlan()
    {
        ++_state._transientAliasGeneration; // 뷰 풀이 다음 셋업에서 새 계획으로 다시 만든다
        _state._transientAliasPlan = RenderGraphAliasPlan{};
        if ( _state._settings._bAliasTransients == SW_FALSE )
            return;

        const RenderGraph&                      graph    = _state._graph;
        const vector<RenderGraphPassDesc>&      listPass = _pipelineResource.getDesc()._listPass;
        unordered_map<hashed_string, size_t>    mapCandidateIndex;
        vector<RenderGraphAliasPlan::Candidate> listCandidate;
        const vector<RenderPassAttachment>&     listAttachment = _pipelineResource.getDesc()._listAttachment;
        for ( uint32 attachmentIndex = 0; attachmentIndex < static_cast<uint32>( listAttachment.size() ); ++attachmentIndex )
        {
            const RenderPassAttachment& attachment = listAttachment[attachmentIndex];
            // 나누지 않는 것: 깊이(장면 깊이는 다음 프레임의 깊이 히스토리가 읽는다), 그림자 아틀라스(모멘트 맵은 색 형식이다), 프레임을 넘어 내용을 잇는 첨부(`Load`), 그래프가 모르는 첨부.
            // 메모리 없는 첨부(타일 GPU)는 나눌 바이트가 없고, 나누면 보통 텍스처인 짝이 그 텍스처를 읽게 된다. 멀티샘플 첨부는 SRV 가 없어 셰이더가 읽는 짝과 나눌 수 없다.
            const bool bDepth       = RHIFormatInfo::isDepth( attachment._format );
            const bool bMemoryless  = _pDevice != nullptr && attachment.isMemoryless( _pDevice->getCapabilities()._bLazilyAllocatedMemory != SW_FALSE );
            const bool bTargetOnly  = bMemoryless || attachment.isMultisample();
            const bool bOwnsTexture = bDepth || bTargetOnly || attachment.getOps().usesPreviousFrameContent();
            const bool bOwnSize     = attachment.isFixedSize() || attachment.isShadowAtlas();
            if ( bOwnsTexture || bOwnSize )
                continue; // 크기를 따로 정한 첨부는 풀 크기에서 나온 서술 키(나눗수)로 견줄 수 없다
            const hashed_string& name = attachment._name;
            // 그래프 뒤에 읽는 첨부(NaN 감시가 켜지면 모든 출력)는 나누지 않는다. 나눠 쓴 텍스처는 앞 첨부의 내용이 이미 덮였다. 저장 동작(`resolveStoreOp`)과 같은 판정을 쓴다.
            // shortcut: 계획은 콜백을 묶을 때 한 번 짓는다. 프레임마다 바뀌는 추출(장면 캡처 · gpu.show 대상)은 다음 묶기까지 반영되지 않는다. 그 길이 별칭 첨부를 읽게 되면 추출이 바뀔 때 세대를 올린다.
            if ( isAttachmentExtracted( _state.getMainView(), name ) )
                continue;
            const RenderGraph::ResourceLifetime* pLife = graph.findResourceLifetime( name );
            if ( pLife == nullptr )
                continue;
            // 서술 키 — 같은 텍스처로 넘길 수 있는 조건(형식 · 나눗수 · RW 용도 · 클리어 값, D3D12 의 최적 클리어 값이 서술에 든다).
            // 공간이 다르면 크기가 다를 수 있다(시간 업스케일) — 나눗수와 함께 공간을 싣는다.
            // 클리어 색은 텍스처가 받는 값(sRGB 로 적은 배경색은 풀린 값)이라야 같은 클리어 값끼리 나눈다.
            const bool   bUnordered = RenderGraphPassDesc::isUnorderedAccessAttachment( listPass, attachment._name, _pDevice != nullptr && _pDevice->supportsNativeBindlessSampling() );
            const uint64 descKey    = Hasher{}
                                          .add( static_cast<uint32>( attachment._format ) )
                                          .add( attachment._resolutionDivisor )
                                          .add( static_cast<uint32>( attachment._resolutionSpace ) )
                                          .add( bUnordered )
                                          .add( attachment.getOps()._clearColor )
                                          .finish();
            // 힙에 겹쳐 놓으려면 프레임의 첫 쓰기가 지우기여야 한다(앞 텍스처가 남긴 바이트가 내용이 된다) — RW(컴퓨트가 처음 쓴다)는 빼고 Clear 만 받는다.
            // 멀티샘플을 푼 첨부도 뺀다. 첫 쓰기가 리졸브인데, D3D12 가 놓인 렌더 타깃의 초기화로 받는 것은 지우기 · 버리기 · 복사뿐이다
            // (https://learn.microsoft.com/windows/win32/api/d3d12/nf-d3d12-id3d12device-createplacedresource).
            const bool  bFirstWriteClears = attachment._loadOp == RHIRenderPassLoadOp::Clear && FrameGraphExecutorInternal::isResolveTarget( _pipelineResource.getDesc(), name ) == false;
            const uint8 bPlaceable        = bFirstWriteClears && bUnordered == false ? 1 : 0;
            mapCandidateIndex[name]       = listCandidate.size();
            listCandidate.push_back( RenderGraphAliasPlan::Candidate{ name, descKey, pLife->_firstLevel, pLife->_lastLevel, bPlaceable, attachmentIndex } );
        }

        // 꺼진 효과는 출력 이름이 원본을 가리킨다(`BypassesToSource`) — 그 출력을 읽는 패스가 원본을 읽으므로 원본의 수명이 출력의 끝까지 늘어난다. 둘을 한 구간으로 묶는다.
        // 기록 출력은 나눠도 안전하다. 기록 복사가 그 패스 끝(`copyOutputHistories`)에서 끝나고 셋업은 출력의 서술(형식 · 크기 — 서술 키가 같다)만 읽는다(볼륨 구름 · Fullscreen 출력은 나눈다).
        // 꺼지면 원본으로 우회하는 패스의 기록 출력(TAA)만 옛 계획대로 나누지 않는다. 후보에는 남겨 꺼진 효과의 원본 수명 묶음(아래)이 그 출력을 본다.
        vector<uint8>                      listExcluded( listCandidate.size(), 0 );
        vector<RenderGraphAliasPlan::Join> listJoin;
        for ( const RenderGraphPassDesc& pass : listPass )
        {
            const RenderPassTypeInfo& info = RenderPassTypeInfo::find( pass._type );
            for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
            {
                const auto outputIt = mapCandidateIndex.find( output._attachment );
                if ( outputIt == mapCandidateIndex.end() )
                    continue;
                if ( info.shouldBypassToSource() == false )
                    continue;
                if ( output._historyResource.empty() == false )
                    listExcluded[outputIt->second] = 1;
                for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                {
                    const auto inputIt = mapCandidateIndex.find( input._attachment );
                    if ( input._role != EngineTextureRole::SourceColor )
                        continue;
                    if ( inputIt == mapCandidateIndex.end() )
                    {
                        listExcluded[outputIt->second] = 1; // 원본이 후보가 아니면(깊이 · Load) 출력도 나누지 않는다
                        continue;
                    }
                    listJoin.push_back( RenderGraphAliasPlan::Join{ static_cast<uint32>( inputIt->second ), static_cast<uint32>( outputIt->second ) } );
                }
            }
        }
        // 사슬(꺼진 효과 둘이 잇따라 원본을 가리킨다)도 한 구간이다 — 짝마다 맞추면 한 단계만 전파된다.
        RenderGraphAliasPlan::joinLifetimes( listCandidate, listJoin );
        vector<RenderGraphAliasPlan::Candidate> listAliasable;
        for ( size_t candidateIndex = 0; candidateIndex < listCandidate.size(); ++candidateIndex )
        {
            if ( listExcluded[candidateIndex] == 0 )
                listAliasable.push_back( listCandidate[candidateIndex] );
        }
        _state._transientAliasPlan = RenderGraphAliasPlan::make( listAliasable );
        SW_PROFILE_COUNT( "RT.Frame.transientAliases", _state._transientAliasPlan._mapAliasToOwner.size() );
    }

    bool FrameGraphExecutor::registerFramePassCallbacks()
    {
        RenderGraph& frameGraph = _state._frameGraph;
        frameGraph.clear();
        _frameGraphContext.reset();
        for ( const RenderGraphResourceDesc& resource : _pipelineResource.getDesc()._listResource )
        {
            frameGraph.declareResource( resource._name, resource._type );
        }
        const vector<RenderGraphPassDesc>& listFramePass = _pipelineResource.getDesc()._listFramePass;
        for ( uint32 index = 0; index < static_cast<uint32>( listFramePass.size() ); ++index )
        {
            const RenderGraphPassDesc& pass = listFramePass[index];
            // 접근은 XML 규칙에서 나온다(버퍼 입력 SRV · 출력 UAV · 간접 인자 · 복사 — `RenderPipelineAsset::makeFramePassAccesses`). 패스 번호(`_payload`)는 `_listFramePass` 차례다.
            frameGraph.addPass( pass._name, _pipelineResource.makeFramePassAccesses( pass ),
                                SW_DELEGATE_METHOD( RenderGraphPassExecuteFunction, &FrameGraphExecutor::onFrameGraphPassExecute, this ), pass._queue, index );
        }
        // 비동기 컴퓨트 큐가 없는 백엔드(DX11 · GL · WebGPU · 큐가 하나인 Vulkan 장치)는 AsyncCompute 패스를 그래픽스 큐로 계획한다(능력 표가 정한 길).
        const bool bAsyncCompute = _state._settings._bAsyncCompute != SW_FALSE && _pDevice != nullptr && _pDevice->getCapabilities()._bAsyncCompute != SW_FALSE;
        frameGraph.setAsyncComputeSupported( bAsyncCompute );
        // 프레임 패스가 없는 파이프라인(미리보기 · 시험 파이프라인)은 빈 그래프다 — 컬링 · 그리드 등은 PSO 도 없다(`FramePSOManager::getEnginePSO`).
        if ( listFramePass.empty() )
            return true;
        // 등록한 자원(`RenderGraphImportedResourceTable`)의 전이는 레벨 콜백이 낸다. 등록하지 않은 자원은 아직 패스가 스스로 전이한다(렌더 그래프 접근 핸들 ② 의 차례).
        frameGraph.setLevelPrologue( SW_DELEGATE_METHOD( RenderGraphLevelPrologueFunction, &FrameGraphExecutor::onFrameGraphLevelPrologue, this ) );
        frameGraph.setQueueBoundary( SW_DELEGATE_METHOD( RenderGraphQueueBoundaryFunction, &FrameGraphExecutor::onFrameGraphQueueBoundary, this ) );
        if ( frameGraph.compile() == false )
        {
            SW_LOG_ERROR_ID( "FrameGraphExecutor.FrameGraphCompileFailed", "Frame graph (_listFramePass) could not be compiled - see the cycle report above" );
            return false;
        }
        return true;
    }

    void FrameGraphExecutor::recordFrameGraph( IRHIDevice* pDevice )
    {
        _importedResourceTable.reset();
        const RenderGraph::PassBarrierFunction pfnFullBarrier = SW_DEV_ONLY_FUNCTION( &issueFullBarrier<IRHICommandList> );
        _state._gpuMessages.setRingBarrier( pfnFullBarrier );
        _framePassExecutor.beginFrame( *_pCmd, _importedResourceTable );
        RenderGraph& frameGraph = _state._frameGraph;
        // 장벽 누락 찾기(`-gv_serializePasses`)는 프레임마다 패킷의 설정 사본으로 두 그래프에 건다. 프레임 그래프가 뷰 그래프보다 먼저 기록된다.
        const RenderGraph::PassBarrierFunction pfnPassBarrier = _state._settings._bSerializePasses != SW_FALSE ? pfnFullBarrier : nullptr;
        frameGraph.setPassBarrier( pfnPassBarrier );
        _state._graph.setPassBarrier( pfnPassBarrier );
        // 뷰 그래프는 프레임 그래프의 비동기 결과를 처음 읽는 패스 앞에서 조인한다(`RenderPassTypeInfo::overlapsAsyncCompute`).
        _state._graph.setAsyncProducer( &frameGraph );
        // 주인이 등록한 접근이 프레임 그래프의 시작이자 끝이다(언리얼 RegisterExternalBuffer) — 그래프가 끝에 되돌린다.
        frameGraph.importResources( _importedResourceTable );
        // 이번 프레임에 일이 없는 패스(입자 · 스킨 · 프로브 …)는 계획에서 뺀다 — 표시 · 타임스탬프 · 전이와 빈 비동기 묶음의 큐 왕복이 없어진다.
        // 여기 뒤의 그래프 밖 그리기 · 뷰의 메시 패스가 선언 없이 읽는 것을 컴퓨트 큐가 쓰면 포크하자마자 조인해야 한다 — 그런 프레임은 계획이 모두 그래픽스 큐로 돌린다.
        frameGraph.setReadsAfterGraph( _framePassExecutor.getReadsAfterFrameGraph() );
        // 일이 작은 프레임은 포크 · 조인 값이 겹쳐서 얻는 시간보다 커 그래픽스 큐에서 이어 돈다.
        frameGraph.setMinAsyncThreadCount( _state._settings._asyncComputeMinThreads );
        frameGraph.selectPlanForRegistered( _importedResourceTable );
        bool bOk = true;
        if ( frameGraph.getNodeCount() > 0 )
        {
            // 비동기 묶음이 있으면 그래프가 컴퓨트 큐 리스트 하나에 이어 기록하고 마지막 패스 뒤에 한 번 포크한다. 프리패스 리스트는 그 포크와 조인에서 잘려 큐에 나가고 다시 열린다.
            // 묶음이 없으면 프리패스 리스트에 차례로 기록할 뿐이다 — 그때도 같은 길로 돌려 패스마다의 일의 양을 잰다(`RenderGraph::setMinAsyncThreadCount`).
            if ( frameGraph.hasAsyncBatch() && _asyncComputeCommand == nullptr )
                _asyncComputeCommand = pDevice->createAsyncComputeCommandList();
            // 뷰를 워커와 나눠 기록할 수 있으면 포크를 미뤄 그 기록과 겹쳐 낸다. 리스트 하나는 내기 전에 다시 열 수 없어 포크 뒤는 다른 리스트에 이어 기록한다.
            const bool bCanOverlapBatch = frameGraph.hasAsyncBatch() && _state._pTaskManager != nullptr && pDevice->getCapabilities()._bParallelCommandRecording != SW_FALSE;
            if ( bCanOverlapBatch && _frameResumeCommand == nullptr )
                _frameResumeCommand = pDevice->createCommandList();
            const IRHIDevice::ScopedPassRecording recordingScope{ *pDevice };
            bOk = frameGraph.executeOnQueues( _frameGraphContext, *pDevice, *_pCmd, _asyncComputeCommand.get(), RenderGraphFinalJoin::Deferred,
                                              bCanOverlapBatch ? _frameResumeCommand.get() : nullptr );
            if ( frameGraph.hasHeldAsyncBatch() )
                _pCmd = _frameResumeCommand.get();
        }
        if ( bOk == false )
            SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.FrameGraphExecuteFailed", "Frame graph could not run - culling, light grid and skinning results are stale this frame" );
        _framePassExecutor.endFrame( *_pCmd );
    }

    void FrameGraphExecutor::onFrameGraphPassExecute( const RenderGraphPassContext& graphContext )
    {
        // 패스 번호(`_payload`)는 `_listFramePass` 차례다(`registerFramePassCallbacks`). 리스트는 그래프가 늘 싣는다 — 직렬 · 큐 실행이 같은 `recordPassBody` 다.
        const vector<RenderGraphPassDesc>& listFramePass = _pipelineResource.getDesc()._listFramePass;
        const uint32                       passIndex     = graphContext._payload;
        SW_ASSERT( passIndex < listFramePass.size() );
        IRHIPassCommandList* const pCmd = graphContext.getCommandList();
        if ( passIndex >= listFramePass.size() || pCmd == nullptr )
            return;
        const RenderGraphPassDesc& passDesc = listFramePass[passIndex];
        // 프레임 패스마다 GPU 시간(`GPU.<프레임 패스>` — gpu.timings · 렌더 디버거가 읽는다)을 고정 칸 쌍에 쓴다. 게이트는 뷰 패스와 같다(계측 스위치 · 칸 수).
        // 비동기 컴퓨트 큐 리스트(pCmd != _pCmd)는 백엔드가 큐 사이의 리셋 · 해석 순서와 시계를 대조했을 때만 잰다(`IRHIDevice::isComputeQueueTimestampComparable`).
        uint32 timestampBeginSlot = ScopedGPUPass::kNoTimestamp;
#if SW_PROFILE_COMPILED
        const uint32 frameSlot        = GPUTimestampSlotLayout::findFramePassSlot( passIndex );
        const bool   bQueueComparable = pCmd == _pCmd || ( _pDevice != nullptr && _pDevice->isComputeQueueTimestampComparable() );
        const bool   bWriteGPUTime    = _pDevice != nullptr && bQueueComparable && _state._gpuPassTimeline.isRecording() && frameSlot != constant::InvalidIndex::kUint32 &&
                                        ( frameSlot + 1u ) < _pDevice->getTimestampSlotCount();
        if ( bWriteGPUTime )
            timestampBeginSlot = frameSlot;
#endif
        // 이벤트 표시 + 브레드크럼(시작 · 끝) + GPU 시간 한 벌 — 캡처 · 장치 손실 보고 · 프레임 프로파일러에 프레임 패스 이름(XML 의 `_name`)이 남는다.
        const ScopedGPUPass scope{ *pCmd, passDesc._name.view(), timestampBeginSlot };
        // 패스 몸통은 선언한 접근 핸들로만 등록 자원을 받는다(`RenderGraphPassContext::getBuffer` · `uavBarrier`) — 표와 이 패스의 리스트를 문맥에 싣는다.
        RenderGraphPassContext passContext = graphContext;
        passContext._pResourceTable        = &_importedResourceTable;
        _framePassExecutor.executePass( passDesc._type, passContext );
    }

    void FrameGraphExecutor::onGraphLevelPrologue( const RenderGraphLevelContext& levelContext )
    {
        // 뷰 그래프 — 등록 자원은 기록하는 뷰의 엔진 자원 표다(`registerViewResources`). 첨부는 그 뷰의 풀에서 찾는다.
        const ViewRecord& record = *static_cast<const ViewRecord*>( levelContext._pUserData );
        _graphBarriers.issue( levelContext, record._resourceTable, record._pView->_transientPool, _frameArena );
    }

    void FrameGraphExecutor::onFrameGraphLevelPrologue( const RenderGraphLevelContext& levelContext )
    {
        _graphBarriers.issue( levelContext, _importedResourceTable, _state.getMainView()._transientPool, _frameArena );
    }

    void FrameGraphExecutor::onGraphPassExecute( const RenderGraphPassContext& graphContext )
    {
        if ( _pDevice == nullptr )
            return;

        // 패스 번호(`_payload`)는 파이프라인 패스 차례이고 그 뒤가 모듈 확장 패스다(`registerPassCallbacks`) — 이름 해시로 다시 찾지 않는다.
        const vector<RenderGraphPassDesc>& listPass    = _pipelineResource.getDesc()._listPass;
        const uint32                       passCount   = static_cast<uint32>( listPass.size() );
        const uint32                       passIndex   = graphContext._payload;
        const bool                         bModulePass = passIndex >= passCount;
        const uint32                       moduleIndex = bModulePass ? passIndex - passCount : 0u;
        SW_ASSERT( bModulePass == false || moduleIndex < _extensionHost.getPasses().size() );
        if ( bModulePass && moduleIndex >= _extensionHost.getPasses().size() )
            return;
        // 이번 뷰에 할 일이 없는 패스(뷰 패스 고르기)는 이 뷰의 실행 계획에 없다(`selectGraphPlan`) — 여기 오지 않는다.
        const ViewRecord& record = *static_cast<const ViewRecord*>( graphContext._pUserData );
        SW_ASSERT( bModulePass || isPassDisabledInView( *record._pView, passIndex ) == false );

        // 패스 로컬 상태를 새로 만든다. 주의: 멤버 _pCmd 를 저장하고 복원하는 방식은 "한 번에 한 패스만 돈다" 는 전제라 병렬 기록에서 서로를 덮어쓴다.
        // 패스 슬롯(= 패스 번호)의 컨텍스트에 프레임 시드를 대입한다. 복사본을 새로 만들면 값 목록과 레지스트리가 프레임마다 다시 늘어난다.
        // 슬롯 수는 기록 전에 맞춰 둔다(`beginViewRecord`, `FramePassContextSlots` — 워커는 제 칸만 고친다).
        SW_ASSERT( passIndex < record._passContextSlots.size() );
        if ( passIndex >= record._passContextSlots.size() )
            return;
        FramePassContext& passContext = record._passContextSlots.getSlot( passIndex );
        {
            SW_PROFILE_SCOPE( "RT.Pass.contextCopy" ); // 값 목록 · 레지스트리 맵 복사(패스마다)
            passContext = *record._pSeed;
        }
        passContext._passName = graphContext._passName;
        passContext._pCmd     = graphContext.getCommandList(); // 직렬 · 병렬 모두 그래프가 패스의 리스트를 싣는다(`recordPassBody`) — 패스 기록 면만
        // 패스 몸통은 뷰 엔진 자원(`ViewGraphResource`)을 선언한 핸들로만 받고 패스 안 왕복도 그 핸들로 옮긴다 — 이 뷰의 표를 실은 문맥을 넘긴다(몸통이 도는 동안만 산다).
        RenderGraphPassContext viewGraphContext = graphContext;
        viewGraphContext._pResourceTable        = &record._resourceTable;
        passContext._pGraphPass                 = &viewGraphContext;
        // PassCB 슬롯은 첫 그리기가 올릴 때 받는다(`bindForDraw`).
        if ( passContext._pCmd == nullptr )
            return;
        if ( bModulePass )
        {
            executeExtensionPass( passContext, _extensionHost.getPasses()[moduleIndex] );
            passContext._pCmd->endRenderPass(); // 모듈 패스는 렌더 패스를 열어 두지 않는다 — 앞 패스가 열어 둔 것도 여기까지다
            return;
        }

        // 타입은 로드 시점에 한 번 해석해 둔 값을 쓴다. 여기서 문자열을 다시 비교하면 디스패치와
        // PSO 생성이 서로 다른 표기를 받아 줄 여지가 생긴다.
        const RenderGraphPassDesc& passDesc = listPass[passIndex];
        // 개발 보기 `gpu.show <첨부>` 는 Present(주 출력에 그리는 후처리 체인)가 선언 밖 첨부를 읽는 유일한 길이다 — 무엇을 보일지가 실행 중에 바뀌어(개발 명령) 선언으로 적을 수 없다.
        // 패스 몸통은 전체 리스트에 닿지 않으므로 실행기(그래프 문맥의 friend — 이 한 자리)가 몸통 앞에서 이 패스의 리스트로 옮긴다(개발 전용).
        if ( RenderPassTypeInfo::find( passDesc._type ).isPostChainOutput() && graphContext._pCommandList != nullptr )
            prepareVisualizedAttachment( *record._pView, *graphContext._pCommandList );

#if SW_PROFILE_COMPILED
        // GPU 시간은 패스 인덱스로 고정된 슬롯 쌍에 기록한다. 패스는 병렬로 기록될 수 있어
        // 흐르는 카운터를 쓰면 경쟁이 된다. 인덱스로 고정하면 각 패스가 자기 슬롯 두 개만 건드린다.
        //
        // 계측에는 비용이 든다. 타임스탬프 하나가 GPU 파이프라인에 표식을 넣고 프레임 끝에
        // resolve 와 읽기가 붙는다. 그래서 (1) Shipping 에서는 이 블록이 통째로 사라지고,
        // (2) Dev 에서도 프로파일러가 켜져 있을 때만 기록한다(`-gv_profileFrames`).
        const uint32 timestampBegin = GPUTimestampSlotLayout::findPassSlot( passIndex );
        // 패스 슬롯은 패스 번호로 고정이라 주 시점만 기록한다(추가 뷰가 같은 슬롯을 다시 쓰면 주 시점의 시간이 덮인다).
        const bool bWriteGPUTime = _pDevice != nullptr && isExtraView( *record._pView ) == false && _state._gpuPassTimeline.isRecording() &&
                                   timestampBegin != constant::InvalidIndex::kUint32 && ( timestampBegin + 1u ) < _pDevice->getTimestampSlotCount();
        if ( bWriteGPUTime )
            passContext._pCmd->writeTimestamp( timestampBegin );
#endif

        executePass( passContext, passDesc );

#if SW_PROFILE_COMPILED
        if ( bWriteGPUTime )
            passContext._pCmd->writeTimestamp( timestampBegin + 1u );
#endif
        // 앞 패스가 열어 둔 렌더 패스를 이 패스가 잇지 않았으면(그리지 않고 끝난 패스) 여기서 닫는다 — 열어 둔 패스는 다음 패스 하나까지만 산다.
        if ( passDesc._bSuspendRenderPass == SW_FALSE )
            passContext._pCmd->endRenderPass();
        // 패스 직후 사본(개발 전용)은 전체 리스트로 뜬다. 다음 패스와 잇는 렌더 패스도 여기서 닫고, 다음 패스는 저장된 내용을 불러 다시 연다.
        if ( isPassCaptured( *record._pView, passDesc ) && graphContext._pCommandList != nullptr )
        {
            passContext._pCmd->endRenderPass();
            _pDebugChecks->recordPassCapture( *graphContext._pCommandList );
        }
        passContext._pGraphPass = nullptr; // 문맥은 이 함수의 지역 값이다 — 몸통 밖에서 가리키지 않는다
    }

    void FrameGraphExecutor::registerViewResources( ViewRecord& record )
    {
        FrameViewTarget&                  view  = *record._pView;
        RenderGraphImportedResourceTable& table = record._resourceTable;
        table.reset();
        view._bTonemapToOutput = canDrawTonemapToOutput( view ) ? SW_TRUE : SW_FALSE;
        // 등록 접근은 이 뷰 그래프의 시작이자 끝이다 — 아래 끝에서 그래프에 들이고, 그래프가 끝에 그 접근으로 되돌린다(패스가 돌지 않아 UAV 로 남은 자원도 다음 사용자가 같은 상태를 본다).
        // 자동 노출 — 이번 프레임에 재는 뷰만(`prepareAutoExposure`). 지난 칸을 읽고 이번 칸에 쓴다.
        if ( view._exposure._history.isWritten() && view._exposure._history.isValid() )
        {
            table.registerTexture( ViewGraphResource::getAutoExposureHistory()._name, 0, view._exposure._history.getPrevious()._texture, RenderGraphAccess::ShaderRead );
            table.registerTexture( ViewGraphResource::getAutoExposureTarget()._name, 0, view._exposure._history.getCurrent()._texture, RenderGraphAccess::ShaderRead );
        }
        // 기록 첨부의 기록 — 쓰는 패스가 도는 뷰만(`applyViewPassSelection`). 지난 프레임의 복사 끝에 셰이더 읽기로 남았다.
        for ( const FrameAttachmentHistory& attachmentHistory : view._listAttachmentHistory )
        {
            if ( attachmentHistory._history.isWritten() && attachmentHistory._history.isValid() )
                table.registerTexture( attachmentHistory._resource, 0, attachmentHistory._history.getCurrent()._texture, RenderGraphAccess::ShaderRead );
        }
        // FSR 1 — 이번 프레임에 키우는 뷰만(`prepareUpscale`).
        if ( view._postProcess._bUpscaleThisFrame == SW_TRUE && view._postProcess._upscaleIntermediate.isValid() )
            table.registerTexture( ViewGraphResource::getUpscaleIntermediate()._name, 0, view._postProcess._upscaleIntermediate._texture, RenderGraphAccess::ShaderRead );
        // 그림자 캐시 층 — 다시 그리는 뷰만 등록하고, 등록이 곧 "이 뷰가 다시 그린다" 다(`prepareShadowCacheLayer`). 층은 모든 뷰가 같아 이번 프레임에 층을 처음 쓰는 뷰가 맡는다.
        // 표시는 맡긴 여기서 내린다 — 뷰들이 함께 기록되는 동안 내리면 뒤 뷰가 못 보고 또 그린다. GPU 는 뷰 차례로 돌아 뒤 뷰는 다시 그린 층을 읽는다.
        // 다시 그리지 않는 프레임은 층이 셰이더 읽기 그대로라 전이가 없다. 복원 PSO 가 없으면 어느 뷰도 층을 쓰지 않는다.
        ShadowCache& cache      = _state._shadowCache;
        const bool   bUsesLayer = ensureShadowCacheLayer( view ) && _psoManager.getEnginePSO( "ShadowCacheRestore" ) != nullptr;
        if ( bUsesLayer && cache.needsRebuild() )
        {
            table.registerTexture( ViewGraphResource::getShadowCacheLayer()._name, 0, cache.getLayer()._texture, RenderGraphAccess::ShaderRead );
            cache.markRebuilt();
        }
        // 후처리 머티리얼의 앞 결과 사본 — 그 자리에 이어 그리는 머티리얼이 있는 뷰만 만들었다(`FramePostProcessMaterials::prepareChain`).
        if ( view._postProcess._chainBeforeTonemap.isValid() )
            table.registerTexture( ViewGraphResource::getPostProcessChainBeforeTonemap()._name, 0, view._postProcess._chainBeforeTonemap._texture, RenderGraphAccess::ShaderRead );
        if ( view._postProcess._chainAfterTonemap.isValid() )
            table.registerTexture( ViewGraphResource::getPostProcessChainAfterTonemap()._name, 0, view._postProcess._chainAfterTonemap._texture, RenderGraphAccess::ShaderRead );
        // 이번 장면 깊이로 HZB 를 짓는 패스(화면 공간 반사)와 2 단계 가림의 뒤 단계(주 시점)가 쓰는 깊이 사본 · HZB · 컬링 버퍼.
        const bool bLateOcclusion = _framePassExecutor.registerViewGraphResources( table, view, isPassEnabledInView( view, _pipelineResource.findUniquePass( "ScreenSpaceReflection" ) ) );
        // 뒤 단계 자원을 등록하지 않은 뷰의 가림 패스와, 주 출력에 마지막으로 그리지 않는 뷰의 Canvas 는 할 일이 없다 — 계획을 고르기 앞에서 뺀다.
        FrameViewResources::applyRecordPassSelection( view, _pipelineResource, bLateOcclusion, &view == _pMainOutputCanvasView );
        _state._graph.importResources( table );
        // 디퍼드 조명 타일 — 조명 패스가 도는 뷰에서 분류를 돌릴 수 있을 때만(능력 · PSO). 이 그래프 안에서 쓰고 버리므로 그래프가 만든다. 등록이 곧 실행 조건이다(`executeTiledLighting`).
        if ( isPassEnabledInView( view, _pipelineResource.findDeferredTilePass() ) && isTiledLightingReady( view ) )
        {
            // 버퍼 칸은 그래프에 하나라 뷰들이 나눠 쓴다 — 이번 프레임에 그리는 뷰 가운데 가장 큰 타일 수로 청한다. 뷰마다 제 크기로 청하면 뒤 뷰가 칸을 키울 때 앞서 준비한 뷰의 핸들이 풀린다.
            uint32 tileCapacity = view._deferredTileCapacity;
            for ( const unique_ptr<FrameViewTarget>& pView : _state._listView )
            {
                if ( pView->_bRenderThisFrame == SW_TRUE )
                    tileCapacity = MathUtil::max( tileCapacity, pView->_deferredTileCapacity );
            }
            constexpr RHIBufferUsage kArgsUsage = RHIBufferUsage::UnorderedAccess | RHIBufferUsage::IndirectArgs | RHIBufferUsage::Raw | RHIBufferUsage::ShaderResource;
            _state._graph.createBuffer( ViewGraphResource::getDeferredTileArgs()._name, RenderGraph::BufferDesc{ static_cast<uint32>( sizeof( RHIDrawIndirectCommand ) ), kDeferredTileClassCount, kArgsUsage } );
            _state._graph.createBuffer( ViewGraphResource::getDeferredTileList()._name,
                                        RenderGraph::BufferDesc{ static_cast<uint32>( sizeof( uint32 ) ), kDeferredTileClassCount * tileCapacity, kRHIStructuredReadWriteUsage } );
        }
        if ( _pDevice != nullptr )
            _state._graph.allocateBuffers( *_pDevice, table );
        selectGraphPlan( view );
    }

    void FrameGraphExecutor::selectGraphPlan( const FrameViewTarget& view )
    {
        const vector<RenderGraphPassDesc>& listPass = _pipelineResource.getDesc()._listPass;
        const TransientAttachmentPool&     pool     = view._transientPool;
        // 칸마다 — 돈다 · 빠지고 출력은 그대로이거나 없다 · 빠지고 출력이 원본을 가리킨다. 같은 패스가 빠져도 가리키는지가 다르면 읽는 쪽의 전이가 다르다.
        constexpr uint8 kOmitted   = 1;
        constexpr uint8 kForwarded = 2;
        _listScratchPassState.assign( listPass.size(), 0 );
        for ( uint32 passIndex = 0; passIndex < static_cast<uint32>( listPass.size() ); ++passIndex )
        {
            if ( isPassDisabledInView( view, passIndex ) == false )
                continue;
            const bool bForwarded            = ContainerUtil::containsIf( listPass[passIndex]._listResolvedColorOutput, [&pool]( const RenderGraphPassDesc::ResolvedAttachment& output )
            { return pool.isForwarded( output._attachment ) && pool.resolveName( output._attachment ).empty() == false; } );
            _listScratchPassState[passIndex] = bForwarded ? kForwarded : kOmitted;
        }
        if ( _state._graph.selectPlan( _listScratchPassState ) )
            return;
        unordered_map<hashed_string, hashed_string> mapForward;
        for ( const RenderGraphPassDesc& pass : listPass )
        {
            for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
            {
                if ( pool.isForwarded( output._attachment ) )
                    mapForward[output._attachment] = pool.resolveName( output._attachment );
            }
        }
        _state._graph.addPlan( _listScratchPassState, mapForward );
    }

    EngineTextureRole FrameGraphExecutor::resolveInputRole( EngineTextureRole role )
    {
        // Invalid 는 로드 검증이 첨부 역할로 받지 않는다(tryParseAttachmentRole). 닿으면 원본 색 칸으로 둔다.
        return role < EngineTextureRole::Count ? role : EngineTextureRole::SourceColor;
    }

    void FrameGraphExecutor::registerDeclaredInputs( FramePassContext& context, const RenderGraphPassDesc& passDesc )
    {
        for ( const RenderGraphPassDesc::ResolvedAttachment& input : passDesc._listResolvedInput )
        {
            if ( passDesc.usesAttachmentAsTarget( input._attachment ) )
                continue;
            // 이 뷰에서 빠진 패스의 출력은 걸리지 않는다(`registerPassTexture`) — 로드 검증 3-7 이 선택 입력만 그렇게 읽게 한다.
            registerPassTexture( context, resolveInputRole( input._role ), input._attachment );
        }
        if ( passDesc.findInputByRole( EngineTextureRole::FogVolume ) != nullptr )
        {
            float4 volumeParams = _fog.getFrameFog()._volumeParams;
            volumeParams._x     = isFogVolumeBound( context, passDesc ) ? 1.0f : 0.0f;
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::FogVolumeParams ), volumeParams );
        }
        if ( RenderPassTypeInfo::find( passDesc._type ).usesTranslucentColor() )
            setPassFlag( context, shaderslot::PassFlag::SurfaceFog, isPassEnabledInView( *context._pView, _pipelineResource.findUniquePass( "Fog" ) ) );
    }

    bool FrameGraphExecutor::isFogVolumeBound( const FramePassContext& context, const RenderGraphPassDesc& passDesc ) const
    {
        // 선언한 FogVolume 입력이 걸렸는지가 판정이다 — 빠진 패스의 출력은 걸리지 않는다(`registerPassTexture`).
        const RenderGraphPassDesc::ResolvedAttachment* pVolumeInput = passDesc.findInputByRole( EngineTextureRole::FogVolume );
        return pVolumeInput != nullptr && isPassEnabledInView( *context._pView, _pipelineResource.findUniquePass( "VolumetricFogIntegrate" ) ) &&
               context._pView->_transientPool.findTexture( pVolumeInput->_attachment ) != nullptr;
    }

    bool FrameGraphExecutor::beginColorPass( FramePassContext& context, const hashed_string& colorName, const hashed_string& depthName )
    {
        return beginColorPassMrt( context, &colorName, 1, depthName );
    }

    bool FrameGraphExecutor::beginColorPassMrt( FramePassContext& context, const hashed_string* pColorNames, uint32 colorCount, const hashed_string& depthName )
    {
        const bool bInvalidPassTargets = _pDevice == nullptr || context._pCmd == nullptr || pColorNames == nullptr || colorCount == 0;
        if ( bInvalidPassTargets )
            return false;
        // 앞 칸만 걸고 열면 뒤 출력이 빠진 그림이 된다. 패스를 통째로 건너뛴다(`RHIRenderPassBeginInfo::colors` 와 같은 규칙).
        if ( colorCount > kMaxColorAttachments )
        {
            SW_LOG_ERROR_ID( "FrameGraphExecutor.ColorTargetOverflow", "The pass writing '%#' has %# color outputs, at most %# - skipping the pass", pColorNames[0].c_str(), colorCount, kMaxColorAttachments );
            return false;
        }

        const TransientAttachmentPool&             pool  = context._pView->_transientPool;
        const TransientAttachmentPool::Attachment& depth = pool.find( depthName ); // 빈 이름은 풀에 없는 이름이라 빈 첨부다
        RHIRenderPassBeginInfo::ColorTarget        arrColor[kMaxColorAttachments]{};
        uint32                                     width       = pool.getWidth();
        uint32                                     height      = pool.getHeight();
        bool                                       bViewSized  = false;
        RenderResolutionSpace                      targetSpace = RenderResolutionSpace::Render;
        for ( uint32 colorTargetIndex = 0; colorTargetIndex < colorCount; ++colorTargetIndex )
        {
            const TransientAttachmentPool::Attachment& target = pool.find( pColorNames[colorTargetIndex] );
            arrColor[colorTargetIndex]._texture               = target._texture;
            // 렌더 패스(뷰포트, 시저)는 타깃의 크기를 따른다. 나눗수가 있는 첨부는 프레임보다 작다. 한 패스의 타깃은 크기가 같다(검증).
            if ( colorTargetIndex == 0 && target._texture != nullptr )
            {
                width  = target._width;
                height = target._height;
            }
            // 핸들 0 은 무효다(RHI 가 패스를 열지 않는다). 어느 첨부가 없는지 여기서 이름으로 알리고 패스를 건너뛴다(패스 경로라 한 번만).
            // 잃은 장치에서 못 만든 첨부는 손실의 결과라 알리지 않는다. 한 번 표시도 쓰지 않아 다시 만든 장치의 결함은 그대로 알린다.
            if ( target._texture == nullptr )
            {
                if ( _pDevice->isDeviceLost() == false )
                {
                    SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.ColorTargetDoesNot", "Color target '%#' does not exist this frame - skipping the pass (a missing attachment has handle 0, which is invalid). "
                                                                                   "Check _listOutput and _listAttachment of the pipeline.",
                                          pColorNames[colorTargetIndex].c_str() );
                }
                return false;
            }
            if ( colorTargetIndex == 0 )
            {
                bViewSized  = target._bViewSized != 0;
                targetSpace = target._space;
            }
            arrColor[colorTargetIndex]._storeOp = resolveStoreOp( context, pColorNames[colorTargetIndex], target._ops._storeOp );
            // 클리어 색은 타깃 첨부의 선언이다(풀에 있는 첨부라 그 선언 그대로).
            arrColor[colorTargetIndex]._clearColor = target._ops._clearColor;
        }
        // 타깃을 모두 찾은 뒤에 청한다 — 열지 못한 패스가 첫 지우기를 가져가면 아무도 지우지 않는다.
        for ( uint32 colorTargetIndex = 0; colorTargetIndex < colorCount; ++colorTargetIndex )
        {
            arrColor[colorTargetIndex]._loadOp = claimLoad( context, pColorNames[colorTargetIndex] );
        }
        context.beginRenderPass( RHIRenderPassBeginInfo::colors( arrColor, colorCount )
                                     .setDepth( depth._texture, claimLoad( context, depthName ), resolveStoreOp( context, depthName, depth._ops._storeOp ), depth._ops._clearDepth, depth._ops._clearStencil )
                                     .setExtent( RHIPhysicalExtent{ width, height } ) );
        applyViewRectViewport( context, width, height, bViewSized, targetSpace );
        applyPassResolutionSpace( context, targetSpace );
        return true;
    }

    void FrameGraphExecutor::applyViewRectViewport( FramePassContext& context, uint32 targetWidth, uint32 targetHeight, bool bViewSized, RenderResolutionSpace space ) const
    {
        // 렌더 패스는 타깃 전체를 뷰포트 · 가위로 연다. 뷰 크기 첨부는 사각형 안만 그린다(자동 렌더 배율 — 풀은 그대로). 사각형이 풀 전체면 바꾸지 않는다.
        // 사각형은 타깃의 해상도 공간 것이다(시간 업스케일 뒤 패스는 출력 공간 사각형).
        const uint32 width  = context._pView->scaleToRect( targetWidth, bViewSized, space, true );
        const uint32 height = context._pView->scaleToRect( targetHeight, bViewSized, space, false );
        if ( width == targetWidth && height == targetHeight )
            return;
        context._pCmd->setViewport( RHIViewport{ static_cast<float32>( width ), static_cast<float32>( height ) } );
        context._pCmd->setScissorRect( RHIScissorRect{ 0, 0, width, height } );
    }

    void FrameGraphExecutor::applyPassResolutionSpace( FramePassContext& context, RenderResolutionSpace space ) const
    {
        // 셰이더의 픽셀 거리(PassTexture::getPassRectSize)가 이 비트로 공간을 고른다.
        setPassFlag( context, shaderslot::PassFlag::OutputSpace, space == RenderResolutionSpace::Output );
    }

    void FrameGraphExecutor::setPassFlag( FramePassContext& context, shaderslot::PassFlag flag, bool bEnabled )
    {
        // 패스 플래그는 뷰가 씨앗으로 채웠다(applyViewEngineConstants) — 이 패스의 비트 하나만 바꾼다.
        shaderslot::PassFlag flags     = shaderslot::PassFlag::None;
        uint32               valueSize = 0u;
        const uint8*         pFlags    = context._passValues.find( EngineConstantNames::getBuiltin().get( EngineConstant::Flags ), valueSize );
        if ( pFlags != nullptr && valueSize >= sizeof( flags ) )
            Memory::copy( &flags, pFlags, sizeof( flags ) );
        flags = bEnabled ? EnumUtil::setFlag( flags, flag ) : EnumUtil::clearFlag( flags, flag );
        context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::Flags ), static_cast<uint32>( flags ) );
    }

    void FrameGraphExecutor::beginDepthOnlyPass( FramePassContext& context, const hashed_string& depthName )
    {
        if ( context._pCmd == nullptr )
            return;
        const TransientAttachmentPool&             pool   = context._pView->_transientPool;
        const TransientAttachmentPool::Attachment& depth  = pool.find( depthName );
        const uint32                               width  = depth._texture != nullptr ? depth._width : pool.getWidth();
        const uint32                               height = depth._texture != nullptr ? depth._height : pool.getHeight();
        context.beginRenderPass(
            RHIRenderPassBeginInfo::depthOnly( depth._texture, claimLoad( context, depthName ), resolveStoreOp( context, depthName, depth._ops._storeOp ), depth._ops._clearDepth, depth._ops._clearStencil )
                .setExtent( RHIPhysicalExtent{ width, height } ) );
        applyViewRectViewport( context, width, height, depth._texture == nullptr || depth._bViewSized != 0, depth._space );
        applyPassResolutionSpace( context, depth._space );
    }

    uint32 FrameGraphExecutor::computeShadowTileCountPerView() const
    {
        return _state._frameShadow._layout.getCascadeCount() + static_cast<uint32>( _state._frameShadow._listLocalTile.size() );
    }

    bool FrameGraphExecutor::prepareShadowCacheLayer( FramePassContext& context, const hashed_string& atlasName, bool bTransparentBatch )
    {
        ShadowCache& cache = _state._shadowCache;
        if ( cache.usesCacheLayer() == false || context._pCmd == nullptr )
            return false;
        // 복원 PSO 가 없으면(셋업이 알렸다) 캐시한 타일의 정적 메시가 빠진다 — 이 프레임은 캐시 없이 다 그린다.
        if ( _psoManager.getEnginePSO( "ShadowCacheRestore" ) == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.ShadowCacheNoRestorePSO", "Shadow cache restore PSO is missing - cached point/spot shadows are drawn without the cache" );
            return false;
        }
        // 층은 기록 전에 만들었다(`ensureShadowCacheLayer`) — 여기서는 만들지 않는다. 아틀라스와 크기가 다르면(그 뒤에 바뀌었다) 이 프레임은 캐시 없이 다 그린다.
        const TransientAttachmentPool::Attachment& atlas         = context._pView->_transientPool.find( atlasName );
        const TransientAttachmentPool::Attachment& layer         = cache.getLayer();
        const bool                                 bNoTexture    = atlas._texture == nullptr || layer._texture == nullptr;
        const bool                                 bShapeDiffers = layer._width != atlas._width || layer._format != atlas._format;
        if ( bNoTexture || bShapeDiffers )
            return false;
        if ( context._pGraphPass->isRegistered( ViewGraphResource::getShadowCacheLayer() ) )
        {
            // 이 뷰가 이번 프레임의 다시 그리기를 맡았다(`registerViewResources`). 캐시 층을 지우고 캐시하는 타일마다 정적 배치만 그린다(그림자 컬링 칸 — 모든 그림자 볼륨을 덮는다). 타일은 모든 뷰가 같아 프레임에 한 번이다.
            context.beginRenderPass( RHIRenderPassBeginInfo::depthOnly( layer._texture, RHIRenderPassLoadOp::Clear, RHIRenderPassStoreOp::Store, layer._ops._clearDepth, layer._ops._clearStencil )
                                         .setExtent( RHIPhysicalExtent{ layer._width, layer._height } ) );
            const RHIPipelineStateHandle                         pso      = _psoManager.getPassPSO( *context._pPassDesc );
            const uint32                                         viewCull = context._cullViewIndex;
            const uint32                                         pending  = _drawCounters.getBuildingPSOBatchCount();
            const vector<ShadowTileDraw>&                        listTile = _state._frameShadow._listLocalTile;
            vector<ShadowTileRef, FrameAllocator<ShadowTileRef>> listCachedTile{ FrameAllocator<ShadowTileRef>{ _frameArena } }; // 패스마다 기록하는 지역 목록이라 아레나에 둔다
            listCachedTile.reserve( listTile.size() );
            for ( uint32 tileIndex = 0; tileIndex < static_cast<uint32>( listTile.size() ); ++tileIndex )
            {
                if ( cache.getAction( tileIndex ) != ShadowCacheTileAction::DrawAll )
                    listCachedTile.push_back( ShadowTileRef{ &listTile[tileIndex], _state._cullSlots.getLocalShadows().select( tileIndex, context._pView->_shadowCullSlot ), tileIndex } );
            }
            context._shadowCasterFilter = ShadowCasterFilter::StaticOnly;
            drawShadowTiles( context, pso, bTransparentBatch, vector_reference<const ShadowTileRef>( listCachedTile ) );
            context._shadowCasterFilter = ShadowCasterFilter::All;
            context._cullViewIndex      = viewCull;
            context._drawRoot._matrix   = context._pView->_shadow._lightViewProj;
            context.endRenderPass();
            // PSO 를 만드는 중인 배치는 이 층에서 빠졌거나 직전 변형으로 그려졌다(병렬 기록 중인 다른 패스의 몫이 섞일 수 있다 — 한 번 더 다시 그릴 뿐이다).
            if ( _drawCounters.getBuildingPSOBatchCount() != pending )
                cache.markIncomplete();
            // 층은 이 패스가 깊이 쓰기로 선언했다 — 복원이 읽도록 셰이더 읽기로 옮긴다.
            // 다시 그리지 않는 프레임은 지난번 다시 그린 뒤의 셰이더 읽기 그대로다(전이 없음).
            context._pGraphPass->transition( ViewGraphResource::getShadowCacheLayer(), RenderGraphAccess::ShaderRead );
        }
        return true;
    }

    void FrameGraphExecutor::beginShadowTile( FramePassContext& context, const ShadowTileDraw& tile )
    {
        context._pCmd->setViewport( FrameGraphExecutorInternal::makeCellViewport( tile._cell._x, tile._cell._y, tile._cell._size ) );
        // 타일 행렬은 루트 상수로 싣는다(bindForDraw) — 명령에 값이 들어가 타일끼리 덮지 않고, PassCB 칸을 타일마다 새로 잡지 않는다.
        context._drawRoot._matrix = tile._viewProj;
    }

    bool FrameGraphExecutor::canMergeShadowTiles( RHIPipelineStateHandle pso, vector_reference<const ShadowTileRef> listTile ) const
    {
        // 정점 셰이더는 인스턴스 슬롯 ÷ 슬롯당 칸 수로 타일을 고른다 — 슬롯마다 가시 구간이 따로인 GPU 개수 길에서만 맞다(`GPUScene::fillSlotArgs`).
        const GPUScene& scene      = _state._gpuScene;
        const bool      bScenePath = isDrawMergeEnabled() && _gpuCulling.isGPUCullingActive() && scene.isIndirectCountGPUFilled() &&
                                     _state._listShadowTileView.empty() == false && _state._shadowTileViewBuffer._srv != kInvalidDescriptorIndex;
        if ( bScenePath == false )
            return false;
        // 표를 선언하지 않은 셰이더(단계 저장 버퍼 한도 8 인 형식 — CookContract stage_storage_buffer_limit)는 타일을 고르지 못한다. 백엔드 이름 대신 리플렉션으로 본다. 배치 변형은 모두 같은 binding.hlsli 를 읽어 패스 셰이더와 같다.
        const ShaderBindingLayout* pLayout = _psoManager.getCache().findLayout( pso );
        if ( pLayout == nullptr || pLayout->find( EngineStructuredBuffer::ShadowTiles ) == nullptr )
            return false;
        const uint32 viewCount = static_cast<uint32>( _state._listShadowTileView.size() );
        for ( const ShadowTileRef& tile : listTile )
        {
            if ( tile._tileView >= viewCount || scene.isCullSlotReady( tile._cullSlot ) == false )
                return false;
        }
        return true;
    }

    void FrameGraphExecutor::drawShadowTiles( FramePassContext& context, RHIPipelineStateHandle pso, bool bTransparentBatch, vector_reference<const ShadowTileRef> listTile )
    {
        if ( listTile.empty() )
            return;
        SW_PROFILE_SCOPE( "RT.Draw.shadowTiles" ); // 타일 루프의 제출 시간(load/shadow_tiles) — 타일이 없는 프레임은 보고에 나오지 않는다
        if ( canMergeShadowTiles( pso, listTile ) )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::ShadowTiles, _state._shadowTileViewBuffer );
            context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwShadowTileCount ), static_cast<uint32>( _state._listShadowTileView.size() ) );
            // 가시 목록은 모든 슬롯이 나눠 쓰는 하나다 — 첫 타일의 슬롯으로 건다(`registerInstanceBuffer`). 타일마다의 인자 구간은 묶음이 고른다(`drawBatchGroup`).
            context._cullViewIndex = listTile[0]._cullSlot;
            drawGPUBatches( context, pso, bTransparentBatch, nullptr, listTile );
            return;
        }
        for ( const ShadowTileRef& tile : listTile )
        {
            beginShadowTile( context, *tile._pTile );
            context._cullViewIndex = tile._cullSlot;
            drawSceneMeshes( context, pso, bTransparentBatch );
        }
    }

    void FrameGraphExecutor::drawCascadeShadowTiles( FramePassContext& context, bool bTransparentBatch )
    {
        // 그림자는 모든 타일을 덮는 상자로 거른 목록을 쓴다(언리얼의 뷰별 인스턴스 컬링에 해당한다). 끝나면 지금 뷰의 슬롯으로 돌아간다.
        const FrameViewTarget&       view     = *context._pView;
        const ViewShadowData&        shadow   = view._shadow;
        const RHIPipelineStateHandle pso      = _psoManager.getPassPSO( *context._pPassDesc );
        const uint32                 viewCull = context._cullViewIndex;
        context._cullViewIndex                = view._shadowCullSlot;

        // 가상 그림자 페이지가 정적 메시를 담는 프레임은 주 시점의 불투명 캐스케이드가 움직이는 메시만 그린다(lighting.hlsli 가 둘의 최솟값을 쓴다).
        // 추가 뷰의 캐스케이드는 모두 그린다(페이지는 주 시점 절두체로 고른 것이다). 반투명 캐스터는 페이지에 없어 거르지 않는다.
        const bool bExtraView       = isExtraView( view );
        const bool bPagesHoldStatic = _state._virtualShadow.isActive() && bExtraView == false;
        if ( bPagesHoldStatic && bTransparentBatch == false )
            context._shadowCasterFilter = ShadowCasterFilter::MovableOnly;

        // 캐스케이드 하나가 아틀라스 전체면 아틀라스가 생기기 전과 같다 — 뷰포트도 행렬도 바꾸지 않는다(점광 · 스폿은 다른 텍스처다).
        const bool bWholeAtlas = shadow._cascadeCount <= 1 && shadow._arrCascadeTile[0]._cell._size == _state._frameShadow._layout.getAtlasResolution();
        if ( bWholeAtlas )
        {
            drawSceneMeshes( context, pso, bTransparentBatch );
        }
        else
        {
            ShadowTileRef arrCascade[shaderslot::kShadowCascadeMax]{};
            const uint32  cascadeCount = MathUtil::min( shadow._cascadeCount, static_cast<uint32>( shaderslot::kShadowCascadeMax ) );
            for ( uint32 cascadeIndex = 0; cascadeIndex < cascadeCount; ++cascadeIndex )
            {
                // 주 시점의 캐스케이드 타일은 자기 컬링 슬롯의 목록을 그린다(그 캐스케이드 절두체로만 거른 것). 추가 뷰의 캐스케이드는 합친 칸이다.
                const uint32 sharedSlot  = view._shadowCullSlot;
                const uint32 cullSlot    = bExtraView ? sharedSlot : _state._cullSlots.getCascades().select( cascadeIndex, sharedSlot );
                arrCascade[cascadeIndex] = ShadowTileRef{ &shadow._arrCascadeTile[cascadeIndex], cullSlot, view._cascadeTileView + cascadeIndex };
            }
            drawShadowTiles( context, pso, bTransparentBatch, vector_reference<const ShadowTileRef>( arrCascade, cascadeCount ) );
            // 이 패스 컨텍스트는 패스마다 시드의 사본이지만, 기준 행렬로 되돌려 두면 뒤에 무엇이 붙어도 셰이딩과 같은 행렬을 본다.
            context._drawRoot._matrix = shadow._lightViewProj;
        }
        context._shadowCasterFilter = ShadowCasterFilter::All;
        context._cullViewIndex      = viewCull;
    }

    void FrameGraphExecutor::drawLocalShadowTiles( FramePassContext& context, bool bTransparentBatch, bool bCacheLayer )
    {
        const RHIPipelineStateHandle  pso      = _psoManager.getPassPSO( *context._pPassDesc );
        const uint32                  viewCull = context._cullViewIndex;
        const vector<ShadowTileDraw>& listTile = _state._frameShadow._listLocalTile;
        // 캐시한 타일은 캐시 층의 깊이를 픽셀 깊이로 옮긴 뒤(ShadowCacheRestore — 층을 LocalShadowMap 역할 이름으로 건다) 움직이는 배치만 그린다.
        if ( bCacheLayer )
        {
            const TransientAttachmentPool::Attachment& layer = _state._shadowCache.getLayer();
            context._resourceRegistry.registerTexture( EngineTextureRole::LocalShadowMap, layer._texture, layer._srv );
        }
        // 캐시한 타일을 먼저 모두 복원한다 — 칸이 겹치지 않아 순서가 그림을 바꾸지 않고, 그 뒤 움직이는 배치 · 모든 배치를 타일 묶음 둘로 그린다.
        const RHIPipelineStateHandle                         restorePSO = _psoManager.getEnginePSO( "ShadowCacheRestore" );
        vector<ShadowTileRef, FrameAllocator<ShadowTileRef>> listMovableTile{ FrameAllocator<ShadowTileRef>{ _frameArena } }; // 패스마다 기록하는 지역 목록이라 아레나에 둔다
        vector<ShadowTileRef, FrameAllocator<ShadowTileRef>> listAllTile{ FrameAllocator<ShadowTileRef>{ _frameArena } };
        listMovableTile.reserve( listTile.size() );
        listAllTile.reserve( listTile.size() );
        for ( uint32 tileIndex = 0; tileIndex < static_cast<uint32>( listTile.size() ); ++tileIndex )
        {
            // 점광 · 스폿 타일은 모든 뷰가 같으므로 어느 뷰든 그 타일의 슬롯이다(슬롯이 없으면 합친 칸).
            const ShadowTileRef tile{ &listTile[tileIndex], _state._cullSlots.getLocalShadows().select( tileIndex, context._pView->_shadowCullSlot ), tileIndex };
            if ( bCacheLayer == false || _state._shadowCache.getAction( tileIndex ) == ShadowCacheTileAction::DrawAll )
            {
                listAllTile.push_back( tile );
                continue;
            }
            beginShadowTile( context, listTile[tileIndex] );
            drawFullscreen( context, restorePSO );
            listMovableTile.push_back( tile );
        }
        context._shadowCasterFilter = ShadowCasterFilter::MovableOnly;
        drawShadowTiles( context, pso, bTransparentBatch, vector_reference<const ShadowTileRef>( listMovableTile ) );
        context._shadowCasterFilter = ShadowCasterFilter::All;
        drawShadowTiles( context, pso, bTransparentBatch, vector_reference<const ShadowTileRef>( listAllTile ) );
        context._drawRoot._matrix = context._pView->_shadow._lightViewProj;
        context._cullViewIndex    = viewCull;
    }

    void FrameGraphExecutor::registerPassTexture( FramePassContext& context, EngineTextureRole role, const hashed_string& attachmentName )
    {
        // 상태는 옮기지 않는다 — 선언한 입력은 레벨 콜백이 셰이더 읽기로 옮겼다(꺼진 효과가 가리키는 원본은 그 효과 패스의 입력 선언이 옮겼다). 패스 기록 면에는 텍스처 전이가 없다.
        const TransientAttachmentPool::Attachment& attachment = context._pView->_transientPool.find( attachmentName );
        // 이 뷰에 없는 첨부(빠진 패스의 출력: 꺼진 SSAO · 데칼 없는 DBuffer · 타일 없는 점광 그림자 아틀라스)는 걸지 않는다. 셰이더는 그 역할의 기본값을 쓴다.
        if ( attachment._texture == nullptr )
            return;
        context._resourceRegistry.registerTexture( role, attachment._texture, attachment._srv );
        // 원본을 비켜 읽는 효과(블룸)는 그 원본의 텍셀 크기로 비켜야 한다. 반해상도 첨부면 프레임 텍셀의 두 배다. context 는 패스마다 시드의 사본이라 다음 패스로 새지 않는다.
        const optional<float4> texel = computeRoleTexel( role, attachment._width, attachment._height );
        if ( texel.has_value() )
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SourceTexel ), *texel );
    }

    optional<float4> FrameGraphExecutor::computeRoleTexel( EngineTextureRole role, uint32 width, uint32 height )
    {
        const bool bNoPixels = width == 0 || height == 0;
        if ( bNoPixels || role != EngineTextureRole::SourceColor )
            return nullopt;
        const float32 widthF  = static_cast<float32>( width );
        const float32 heightF = static_cast<float32>( height );
        return float4{ 1.0f / widthF, 1.0f / heightF, widthF, heightF };
    }

    void FrameGraphExecutor::bindEngineTextures( FramePassContext& context )
    {
        if ( _pDevice == nullptr || context._pCmd == nullptr )
            return;

        // 주의: 여기서 updateEngineConstants 를 부르지 않는다. 이 함수는 드로우 루프 안에서 불리므로 그러면
        // 드로우마다 라이트와 뷰 행렬을 다시 만들고(정규화, 외적, 4x4 곱 두 번) 카메라를 다시 찾고
        // hashed_string 을 여덟 개씩 intern 한다. 그 값들은 모두 프레임 상수라 execute/executePacket
        // 이 프레임 시드(_state._frameContext)에 한 번만 채우면 되고, 패스 컨텍스트는 그 시드를 복사해 간다.
        // 드로우마다 바뀌는 값은 상수 버퍼에 없다(루트 상수 · 인스턴스 버퍼).

        // DX11 과 GL 은 패스가 이름으로 건 엔진 텍스처를 역할마다 제 칸에 바인딩한다(bindless 에뮬레이션 — shaderslot::emulated 표).
        // DX12 와 VK 는 셰이더가 힙이나 배열을 직접 인덱싱한다. 리플렉션 바인더가 g_<Name>Index 를 채운다.
        if ( _pDevice->supportsNativeBindlessSampling() )
            return;

        // 역할 하나가 칸 하나라 고를 것이 없다 — 한 패스가 어떤 역할을 함께 읽어도 겹치지 않는다(예전에는 네 칸을 나눠 써 선언 밖에서 거는 쿠키 · 노출이 부딪혔다).
        // 이 함수는 드로우 루프 안에서 불린다. 레지스트리는 역할 열거자 배열이라 칸마다 이름 조회가 없다.
        for ( const EngineTextureRole role : EnumRange<EngineTextureRole>{} )
        {
            const RHIBindlessTexture& registered = context._resourceRegistry.getTexture( role );
            if ( registered._srv != kInvalidDescriptorIndex )
                (void)context._pCmd->bindTextureParameter( role, registered._srv ); // 에뮬 칸을 읽는 셰이더라 번호는 0 이다
        }
    }

    RHISurfaceRotation FrameGraphExecutor::PresentTarget::getRotation() const
    {
        return RHISurfaceRotation{
            _transform, RHILogicalExtent{ _width, _height }
        };
    }

    FrameGraphExecutor::PresentTarget FrameGraphExecutor::resolveScreenTarget( const PresentTarget& target ) const
    {
        PresentTarget screen       = target;
        screen._texture            = _displayEncode.getScreenTarget();
        screen._transform          = _pDevice->getTargetTransform( screen._texture );
        screen._format             = _pDevice->getUITargetFormat(); // 화면 대상(스왑체인 · HDR 의 UI RT)은 모두 UI 대상 포맷이다
        screen._bCapture           = SW_FALSE;
        screen._bCaptureToBack     = SW_FALSE;
        screen._bCaptureFromOutput = SW_FALSE;
        return screen;
    }

    bool FrameGraphExecutor::shouldDrawCaptureOnScreen( const PresentTarget& target ) const
    {
        return target._bCaptureToBack == SW_TRUE && _pDevice->getTargetTransform( _displayEncode.getScreenTarget() ) != RHISurfaceTransform::Identity;
    }

    FrameGraphExecutor::PresentTarget FrameGraphExecutor::resolvePresentTarget( const FrameViewTarget& view, const bool bSceneLayer ) const
    {
        // 렌더 텍스처와 호스트 타깃 뷰는 자기 출력 전체, 주 시점과 화면 사각형 뷰는 주 출력(백버퍼, 게임 뷰 RT)이다. 스크린샷 실행이면 백버퍼 대신 캡처
        // 텍스처에 그린다. 백버퍼는 핸들이 없어 읽을 수 없고, 후처리와 UI 가 끝난 최종 화면을 볼 방법이 그것뿐이다. 캡처는 주 출력만 받는다.
        RHITextureHandle ownOutput{ 0 };
        const bool       bExtraView          = isExtraView( view );
        const bool       bExtraViewOwnOutput = bExtraView && view._output._type == RenderViewOutputType::RenderTexture && view._output._pTexture != nullptr;
        if ( bExtraViewOwnOutput )
            ownOutput = view._output._pTexture->getHandle();
        else if ( bExtraView && view._output._type == RenderViewOutputType::ViewportTarget )
            ownOutput = view._output._viewportTarget;
        const bool bOwnOutput     = ownOutput != nullptr;
        const bool bCaptureActive = _pCapture != nullptr && _pCapture->isPresentCaptureActive(); // 개발 도구가 없는 구성은 캡처가 없다
        const bool bCapture       = bOwnOutput == false && ( _state._outputRenderTarget == nullptr ) && bCaptureActive;
        // 캡처를 백버퍼로 옮기는 것은 출력이 곧 백버퍼일 때만이다. 크기를 덮어쓴 출력(초상화 베이크)은 화면에 나가지 않는다(크기가 다르면 복사도 안 된다).
        const bool bCaptureToBack = bCapture && RHILogicalExtent{ _state._outputWidth, _state._outputHeight } == _pDevice->getBackBufferExtent();
        // 출력이 RT(에디터 게임 뷰)면 그 RT 에 그대로 그리고 끝에 캡처로 복사한다. 화면 사각형 뷰도 같은 RT 에 겹쳐 그리므로 뷰마다 복사하면
        // 마지막 복사가 화면과 같다.
        const bool bCaptureFromOutput = bOwnOutput == false && _state._outputRenderTarget != nullptr && bCaptureActive;

        PresentTarget target{};
        // 주 출력이 화면이면 화면 대상(`kRHIBackBufferTexture`, 스왑체인)이다. 미리 돌린 화면이면 그리는 쪽이 대상 회전(`_transform`)으로 돌려 쓴다.
        // HDR 출력이면 장면(Present)은 장면 출력 RT, 나머지(Canvas)는 UI RT 다 — 끝에 FrameDisplayEncode 가 합성 · 인코딩해 스왑체인으로 옮긴다.
        const RHITextureHandle sceneTarget = bSceneLayer ? _displayEncode.getSceneTarget() : RHITextureHandle{ 0 };
        const RHITextureHandle mainOutput  = _state._outputRenderTarget != nullptr ? _state._outputRenderTarget : sceneTarget != nullptr ? sceneTarget
                                                                                                                                         : _displayEncode.getScreenTarget();
        target._texture                    = bOwnOutput ? ownOutput : bCapture ? _pCapture->getPresentCaptureTexture()
                                                                               : mainOutput;
        target._width                      = bOwnOutput ? view._output._width : _state._outputWidth;
        target._height                     = bOwnOutput ? view._output._height : _state._outputHeight;
        target._transform                  = _pDevice->getTargetTransform( target._texture );
        // 백버퍼는 디바이스가 채택한 포맷(Vulkan 은 서피스 협상 결과)이고, 텍스처는 그 텍스처가 기록한 포맷이다.
        target._format             = ( target._texture == kRHIBackBufferTexture ) ? _pDevice->getBackBufferFormat() : _pDevice->getTextureFormat( target._texture );
        target._bOwnOutput         = bOwnOutput ? SW_TRUE : SW_FALSE;
        target._bCapture           = bCapture ? SW_TRUE : SW_FALSE;
        target._bCaptureToBack     = bCaptureToBack ? SW_TRUE : SW_FALSE;
        target._bCaptureFromOutput = bCaptureFromOutput ? SW_TRUE : SW_FALSE;
        return target;
    }

    bool FrameGraphExecutor::isLastSwapchainWriter( const RenderGraphPassDesc& passDesc ) const
    {
        return _pLastSwapchainWriter == nullptr || &passDesc == _pLastSwapchainWriter;
    }

    void FrameGraphExecutor::registerRainOcclusion( FramePassContext& context ) const
    {
        const FrameRainOcclusion& rain = _state._rainOcclusion;
        if ( rain.isDrawn() )
            context._resourceRegistry.registerTexture( EngineTextureRole::RainOcclusion, rain.getDepth()._texture, rain.getDepth()._srv );
    }

    void FrameGraphExecutor::drawRainOcclusion()
    {
        FrameRainOcclusion& rain = _state._rainOcclusion;
        // 그림자 패스 밖의 그리기다 — 방향광 그림자 패스(깊이 역할 ShadowMap)의 PSO 와 그 서술(머티리얼 거르기)로 그린다.
        const RenderGraphPassDesc*   pShadowPass = nullptr;
        const RHIPipelineStateHandle pso         = FrameRainOcclusion::findShadowPSO( _psoManager, _pipelineResource, pShadowPass );
        const bool                   bNoRainDraw = rain.isActive() == false || pso == nullptr;
        if ( bNoRainDraw || _pCmd == nullptr )
            return;
        SW_PROFILE_SCOPE( "RT.RainOcclusion" );
        // 그림자 타일과 같은 그리기다 — 그림자 PSO · 머티리얼 변형이 루트 상수 행렬(g_SwDrawMatrix)로 투영한다. 컬링만 맵의 슬롯이다.
        FramePassContext& context = _scratchPassContext;
        context                   = _state._frameContext;
        context._pCmd             = _pCmd;
        context._passType         = "Shadow";
        context._pPassDesc        = pShadowPass;
        context._cullViewIndex    = rain.getCullSlot();
        context._resourceRegistry.reset();
        registerLightBuffer( context );
        registerSurfaceDeformLayer( context );
        context._drawRoot._matrix = rain.getViewProjection();

        const RHITextureSlot& depth = rain.getDepth();
        _pCmd->transitionTextureToRenderTarget( depth._texture );
        _pCmd->beginRenderPass( RHIRenderPassBeginInfo::depthOnly( depth._texture, RHIRenderPassLoadOp::Clear ).setExtent( RHIPhysicalExtent{ depth._desc._width, depth._desc._height } ) );
        drawSceneMeshes( context, pso, false );
        _pCmd->endRenderPass();
        _pCmd->transitionTextureToShaderRead( depth._texture );
        rain.markDrawn();
    }

    void FrameGraphExecutor::drawVirtualShadowPages()
    {
        FrameVirtualShadow& pages = _state._virtualShadow;
        if ( pages.getPageDraws().empty() || _pCmd == nullptr )
            return;
        // 그릴 페이지가 있는 프레임은 PSO 가 있다 — `FrameRenderer::prepareVirtualShadow` 가 없으면 입력을 주지 않는다.
        const RenderGraphPassDesc*   pShadowPass = nullptr;
        const RHIPipelineStateHandle pso         = FrameRainOcclusion::findShadowPSO( _psoManager, _pipelineResource, pShadowPass );
        const RHIPipelineStateHandle clearPSO    = _psoManager.getEnginePSO( "VirtualShadowPageClear" );
        if ( pso == nullptr || clearPSO == nullptr )
            return;
        SW_PROFILE_SCOPE( "RT.VirtualShadowPages" );
        FramePassContext& context = _scratchPassContext;
        context                   = _state._frameContext;
        context._pCmd             = _pCmd;
        context._passType         = "Shadow";
        context._pPassDesc        = pShadowPass;
        context._resourceRegistry.reset();
        registerLightBuffer( context );
        registerSurfaceDeformLayer( context );
        context._shadowCasterFilter = ShadowCasterFilter::StaticOnly;

        const uint32          pending = _drawCounters.getBuildingPSOBatchCount();
        const RHITextureSlot& pool    = pages.getPool();
        _pCmd->transitionTextureToRenderTarget( pool._texture );
        // 풀은 캐시다 — 지우지 않고 열고, 새 페이지의 칸만 1 로 지운 뒤 그린다.
        _pCmd->beginRenderPass( RHIRenderPassBeginInfo::depthOnly( pool._texture, RHIRenderPassLoadOp::Load ).setExtent( RHIPhysicalExtent{ pool._desc._width, pool._desc._height } ) );
        constexpr uint32 kPageTexels = VirtualShadowClipmap::kPageTexels;
        for ( const VirtualShadowPageDraw& draw : pages.getPageDraws() )
        {
            _pCmd->setViewport( FrameGraphExecutorInternal::makeCellViewport( draw._cellX * kPageTexels, draw._cellY * kPageTexels, kPageTexels ) );
            drawFullscreen( context, clearPSO );
            context._drawRoot._matrix = draw._viewProj;
            context._cullViewIndex    = pages.getCullSlot( draw._level );
            drawSceneMeshes( context, pso, false );
        }
        _pCmd->endRenderPass();
        _pCmd->transitionTextureToShaderRead( pool._texture );
        pages.markDrawn();
        // 머티리얼 PSO 를 만드는 중이라 빠진 배치가 있으면 다음 프레임에 다시 그린다.
        if ( _drawCounters.getBuildingPSOBatchCount() != pending )
            pages.markIncomplete();
    }

    void FrameGraphExecutor::registerSurfaceDeformLayer( FramePassContext& context ) const
    {
        const SurfaceDeformLayer* const pDeform  = _state._surfaceDeform._pLayer.get();
        const RHITextureSlot* const     pTexture = pDeform != nullptr ? pDeform->findLayerTexture() : nullptr;
        if ( pTexture != nullptr )
            context._resourceRegistry.registerTexture( EngineTextureRole::SurfaceDeform, pTexture->_texture, pTexture->_srv );
    }

    void FrameGraphExecutor::registerVirtualShadowPool( FramePassContext& context ) const
    {
        if ( _state._virtualShadow.isActive() == false )
            return;
        const RHITextureSlot& pool = _state._virtualShadow.getPool();
        context._resourceRegistry.registerTexture( EngineTextureRole::VirtualShadowPool, pool._texture, pool._srv );
    }

    void FrameGraphExecutor::registerWaterRippleLayer( FramePassContext& context ) const
    {
        if ( const RHITextureSlot* const pLayer = _state._waterRipple.findLayerTexture() )
            context._resourceRegistry.registerTexture( EngineTextureRole::WaterRipple, pLayer->_texture, pLayer->_srv );
    }

    void FrameGraphExecutor::registerInstanceBuffer( FramePassContext& context )
    {
        // 이름 "SwInstances" ↔ binding.hlsli 의 g_SwInstances / PassCB g_SwInstancesIndex (canonical 매칭). 칸 순 버퍼라 인스턴스 번호는 칸이다.
        const GPUScene& scene = _state._gpuScene;
        if ( FrameGraphExecutorInternal::registerCountedBuffer( context, EngineStructuredBuffer::Instances, scene.getInstanceBuffer(), EngineConstant::SwInstanceCount,
                                                                scene.getInstanceSlotCount() ) == false )
            return;

        // 배치 표. 패스당 한 번 건다. 배치마다 다른 값(인스턴스 시작 · 모프 풀 시작 · 정점 풀 시작)이 모두 여기 있어
        // 드로우는 배치 번호만 실어 나른다. 그래서 같은 PSO 의 배치들을 멀티 드로우 하나로 낼 수 있다.
        FrameGraphExecutorInternal::registerCountedBuffer( context, EngineStructuredBuffer::Batches, scene.getBatchInfoBuffer(), EngineConstant::SwBatchCount,
                                                           scene.getIndirectCommandCount() );

        // 모프 결과 풀. 패스당 한 번 건다. 배치는 시작 오프셋을 배치 표에 싣는다(드로우 사이에
        // 바인딩이 바뀌지 않는다는 이 엔진의 규약). 안 걸리면 셰이더가 g_SwMorphVerticesIndex 로 알아채고
        // 입력 스트림을 그대로 쓴다.
        const GPUDeformPool& morphPool = _state._deform._meshMorphPool;
        FrameGraphExecutorInternal::registerCountedBuffer( context, EngineStructuredBuffer::MorphVertices, morphPool.getMorphBuffer(), EngineConstant::SwMorphVertexCount,
                                                           morphPool.getResultVertexCapacity() );
        // 스킨 칸 표는 패스당 한 번 건다. 스키닝을 디스패치할 수 없으면 걸지 않고, 칸이 있는 인스턴스는 그리지 않는다(레스트 포즈로 대신 그리지 않는다, 풀이 오류를 남겼다).
        // 진단(SkipDispatch)이면 스킨 결과가 없어 걸지 않는다 — 칸 있는 인스턴스는 그 진단에서 그려지지 않는다.
        const bool bSkinDispatched = _state._deform._bDeformDispatchSkipped == SW_FALSE && morphPool.isSkinDispatchable();
        if ( bSkinDispatched && FrameGraphExecutorInternal::registerCountedBuffer( context, EngineStructuredBuffer::SkinResultOffsets, morphPool.getSkinResultOffsetBuffer(),
                                                                                   EngineConstant::SwSkinResultOffsetCount, morphPool.getSkinResultOffsetCount() ) )
        {
            // 스킨 결과는 두 벌이다. 이번 벌의 이동과 지난 프레임 결과가 든 벌의 이동(없으면 무효, 셰이더가 이번 위치를 지난 위치로 쓴다).
            context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwSkinResultShift ), morphPool.getSkinCurrentShift() );
            context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwSkinPreviousShift ), morphPool.getSkinPreviousShift() );
        }

        // 지난 월드 행렬 — 패스당 한 번. 화면 속도를 쓰는 패스의 정점 셰이더만 읽는다. 안 걸리면 셰이더가 이번 행렬을 쓴다(속도는 카메라 움직임뿐).
        FrameGraphExecutorInternal::registerCountedBuffer( context, EngineStructuredBuffer::PreviousInstanceWorlds, scene.getPreviousInstanceWorldBuffer(),
                                                           EngineConstant::SwPreviousInstanceWorldCount, scene.getPreviousInstanceWorldCount() );

        // 정점 애니메이션(VAT) 표 — 패스당 한 번. 시계는 게임 스레드의 군중 시계(스냅샷)라 인스턴스 시각 오프셋과 더하면 CPU 의 클립 시각이다.
        const GPUVertexAnimationPool& vertexAnimationPool = _state._deform._vertexAnimationPool;
        if ( FrameGraphExecutorInternal::registerCountedBuffer( context, EngineStructuredBuffer::VertexAnimation, vertexAnimationPool.getBuffer(), EngineConstant::SwVertexAnimationCount,
                                                                vertexAnimationPool.getWordCount() ) )
            context._passValues.setFloat( EngineConstantNames::getBuiltin().get( EngineConstant::SwVertexAnimationTime ), scene.getVertexAnimationTime() );
        // 머티리얼 애니메이션 시계(툰 UV 애니메이션) — VAT 와 같은 장면 애니메이션 시계지만 VAT 표와 무관하게 늘 건다.
        context._passValues.setFloat( EngineConstantNames::getBuiltin().get( EngineConstant::SwMaterialTime ), _state._gpuScene.getVertexAnimationTime() );

        // 컬링이 실제로 목록을 만들었을 때만 건다. 안 걸리면 셰이더가 g_SwVisibleInstanceIDsIndex 로 알아채고
        // 배치 시작 + 서수를 쓴다(컬링 없음 경로). 반대로 목록만 걸고 컬링을 안 돌리면 **비어 있는
        // 목록**을 읽어 모두 0 번 인스턴스를 그린다. 그래서 둘은 반드시 같이 켜지고 같이 꺼진다.
        // 목록은 모든 슬롯이 나눠 쓰는 하나다. 슬롯의 구간은 간접 인자의 시작 인스턴스가 건너뛴다(`GPUScene::fillSlotArgs`), 칸 수는 모든 슬롯의 합이다.
        const RHIStructuredBuffer& cullVisible               = _state._gpuScene.getCullVisibleInstances();
        const bool                 bVisibleInstanceListReady = _gpuCulling.isGPUCullingActive() != SW_FALSE && _state._gpuScene.isCullSlotReady( context._cullViewIndex ) &&
                                                               cullVisible._srv != kInvalidDescriptorIndex;
        if ( bVisibleInstanceListReady )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::VisibleInstanceIDs, cullVisible._buffer, cullVisible._srv );
            context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwVisibleSlotCount ), _state._gpuScene.getCullLayout().getVisibleCount() );
            context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwVisiblePerSlot ), _state._gpuScene.getCullLayout()._visiblePerSlot );
            return;
        }
        // 컬링이 없는 길 — 인스턴스 버퍼가 칸 순이라 차례(배치 시작 + 서수)로는 읽을 수 없다. 차례 → 칸 목록(패스 · 레이어로 거르는 슬롯이 있으면 슬롯별 목록)을 같은 자리에 건다.
        // 컬링 목록과 같은 형식이라 한 셰이더가 두 길을 읽는다. 시작 인스턴스는 그 목록 안의 배치 구간이다(`GPUScene::computeStartInstance` · `CPUFilteredSlots`).
        const RHIStructuredBuffer& cpuFilteredList = _state._gpuScene.getCPUFilteredInstanceList();
        if ( cpuFilteredList._buffer != nullptr && cpuFilteredList._srv != kInvalidDescriptorIndex )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::VisibleInstanceIDs, cpuFilteredList._buffer, cpuFilteredList._srv );
            context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwVisibleSlotCount ), _state._gpuScene.getCPUFilteredInstanceListCount() );
        }
    }

    void FrameGraphExecutor::registerPostProcessTextures( FramePassContext& context )
    {
        // 뷰의 후처리 텍스처는 셋업이 이번 프레임에 읽힌 것만 골라 두었다(`applyViewEngineConstants`). 걸린 것이 없으면 셰이더는 그 효과를 끈 상수를 받았다.
        const FrameViewTarget& view = *context._pView;
        if ( view._postProcess._pColorGradingLUT != nullptr )
            context._resourceRegistry.registerTexture( EngineTextureRole::ColorGradingLUT, view._postProcess._pColorGradingLUT->getHandle(), view._postProcess._pColorGradingLUT->getSRV() );
        if ( view._postProcess._pColorGradingLUTBlend != nullptr )
            context._resourceRegistry.registerTexture( EngineTextureRole::ColorGradingLUTBlend, view._postProcess._pColorGradingLUTBlend->getHandle(), view._postProcess._pColorGradingLUTBlend->getSRV() );
        if ( view._postProcess._pBloomDirtMask != nullptr )
            context._resourceRegistry.registerTexture( EngineTextureRole::BloomDirtMask, view._postProcess._pBloomDirtMask->getHandle(), view._postProcess._pBloomDirtMask->getSRV() );
    }

    void FrameGraphExecutor::registerLightBuffer( FramePassContext& context )
    {
        // 2D 빛 쿠키 아틀라스 — 쿠키를 쓴 빛이 있는 프레임에만 역할 텍스처로 건다(셰이더는 g_LightCookieAtlasIndex 로 걸렸는지 본다).
        const Texture2D* pCookieAtlas = _state._cookieAtlas.hasCookies() ? _state._cookieAtlas.findAtlas() : nullptr;
        if ( pCookieAtlas != nullptr )
            context._resourceRegistry.registerTexture( EngineTextureRole::LightCookieAtlas, pCookieAtlas->getHandle(), pCookieAtlas->getSRV() );
        // 개수는 버퍼가 없어도 채운다. 셰이더는 0 이면 빛을 돌지 않는다(앰비언트만).
        context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwLightCount ), _state._lightBuffer.isBindable() ? _state._lightBuffer.getCount() : 0u );
        // 셰이더 읽기 도우미의 범위(빛 · 그림자 타일 · 그리드 · 프로브) — 버퍼의 원소 수다. 걸지 않은 버퍼는 0 이라 아무것도 읽지 않는다.
        context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwLightElementCount ), _state._lightBuffer.isBindable() ? _state._lightBuffer.getBuffer()._capacityElements : 0u );
        // 마스크 볼륨(라이트 버퍼 꼬리, mask_volume.hlsli) — 버퍼를 걸지 않으면 0 이라 읽지 않는다.
        // 가상 그림자의 머리 · 페이지 표는 라이트 버퍼에 실린다 — 버퍼를 걸지 않으면 끈다.
        const bool bVirtualShadow = _state._virtualShadow.isActive() && _state._lightBuffer.isBindable();
        context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::VirtualShadowElement ), bVirtualShadow ? _state._virtualShadow.getElementIndex() : 0u );
        context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwMaskVolumeFirst ), _state._lightBuffer.getMaskVolumeFirst() );
        context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwMaskVolumeCount ), _state._lightBuffer.isBindable() ? _state._lightBuffer.getMaskVolumeCount() : 0u );
        // 지금 그리는 뷰의 라이트 그리드(t12). 없으면(생산자 None, 투영이 깨진 뷰) 셰이더는 목록 전체를 돈다.
        // 그리드 첫 단어와 버퍼는 같이 켜지고 같이 꺼진다 — 첫 단어만 있고 버퍼가 없으면 셰이더가 빈 슬롯을 읽는다(LightGrid::hasGrid 가 둘 다 본다).
        const RHIStructuredBuffer* pGridBuffer = _state._lightBuffer.isBindable() ? _state._lightBuffer.findGridBuffer() : nullptr;
        const bool                 bGridReady  = pGridBuffer != nullptr && pGridBuffer->_buffer != nullptr && pGridBuffer->_srv != kInvalidDescriptorIndex;
        const uint32               gridBase    = bGridReady ? _state._lightBuffer.getGridBase( context._pView->_lightGridIndex ) : constant::InvalidIndex::kUint32;
        context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwLightGridBase ), gridBase );
        context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwLightGridWordCount ), bGridReady ? pGridBuffer->_capacityElements : 0u );
        // 라이트 프로브 SH9 · 반사 프로브 · 스카이 라이트(t13) — 올린 원소가 있는 프레임에만 있다. 셰이더는 g_SwLightProbesIndex 로 걸렸는지 본다.
        // 라이트 버퍼와 따로 건다: 스카이 라이트는 라이트가 하나도 없는 장면에도 있다.
        const RHIStructuredBuffer* pProbeBuffer = _state._lightBuffer.findProbeBuffer();
        if ( pProbeBuffer != nullptr )
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::LightProbes, *pProbeBuffer );
        context._passValues.setUint( EngineConstantNames::getBuiltin().get( EngineConstant::SwLightProbeElementCount ), pProbeBuffer != nullptr ? pProbeBuffer->_capacityElements : 0u );
        if ( _state._lightBuffer.isBindable() == false )
            return;
        const RHIStructuredBuffer& buffer = _state._lightBuffer.getBuffer();
        context._resourceRegistry.registerBuffer( EngineStructuredBuffer::Lights, buffer );
        if ( bGridReady )
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::LightGrid, *pGridBuffer );
    }

    bool FrameGraphExecutor::registerMaterialBuffer( FramePassContext& context, const GPUMeshBatchBinding& binding, RHIPipelineStateHandle pso )
    {
        // 배치의 셰이더 타입에 해당하는 머티리얼 데이터 버퍼. 이름 "SwMaterials" ↔ binding.hlsli 의 g_SwMaterials(t5).
        // 바인더가 리플렉션 슬롯에 걸고, 셰이더는 인스턴스의 materialIndex 로 원소를 읽는다(드로우별 CB 바인딩 없음).
        if ( binding.hasMaterialBuffer() )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::Materials, binding._materialBuffer, binding._materialSRV );
            context._drawRoot._materialCount = binding._materialCount;
            return true;
        }
        // 그룹 버퍼가 없는 배치는 머티리얼 버퍼를 읽지 않는 셰이더로만 그린다(`GPUMeshBatchBinding::canDrawWithMaterialSlot`).
        const ShaderBindingLayout* pLayout = ( context._bindingCache._lastLayoutPSO == pso ) ? context._bindingCache._pLastLayout : _psoManager.getCache().findLayout( pso );
        const ShaderBindingSlot*   pSlot   = ( pLayout != nullptr ) ? pLayout->find( EngineStructuredBuffer::Materials ) : nullptr;
        if ( binding.canDrawWithMaterialSlot( pSlot != nullptr ) )
            return true;
        // 드로우 경로라 프레임마다 찍지 않는다.
        SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.NoMaterialBuffer",
                              "머티리얼 버퍼가 없는 배치를 그리지 않는다(PSO %#, 원소 stride %# - 0 이면 리플렉션이 g_SwMaterials 원소 레이아웃을 주지 않았다). 원인은 앞선 머티리얼 · 업로드 오류다.",
                              pso.getPacked(), pSlot != nullptr ? pSlot->_elementStride : 0u );
        return false;
    }

    RHIBufferSRVIndex FrameGraphExecutor::resolveSharedConstantBuffer( FramePassContext& context, const ShaderBindingLayout& layout, EngineConstantBuffer buffer,
                                                                       SharedConstantBufferTable& table, FramePassContext::BindingCache::SharedCbMemo& memo )
    {
        const ShaderEngineCbPlan& plan = layout.getEngineCbPlan( buffer );
        if ( plan.isEmpty() )
            return kInvalidDescriptorIndex;
        // 링의 구간 쓰기는 다섯 백엔드 모두 기록할 때 장치에 닿는다(DX11 도 즉시 컨텍스트) — 다른 리스트가 올린 칸을 함께 건다.
        const uint64 tableKey   = plan._layoutHash;
        const bool   bSameTable = memo._generation == table.getGeneration() && memo._tableKey == tableKey;
        if ( bSameTable && memo._index != kInvalidDescriptorIndex )
            return memo._index;
        const RHIBufferSRVIndex index = ShaderParameterBinder::resolveSharedConstantBuffer( *context._pCmd, buffer, plan, tableKey, context._resourceRegistry, context._passValues,
                                                                                            table, _state._engineCbRing, context._passName );
        memo._generation              = table.getGeneration();
        memo._tableKey                = tableKey;
        memo._index                   = index;
        return index;
    }

    void FrameGraphExecutor::rememberLayout( FramePassContext& context, RHIPipelineStateHandle pso, const ShaderBindingLayout* pLayout ) const
    {
        FramePassContext::BindingCache& cache = context._bindingCache;
        cache._pLastLayout                    = pLayout;
        // 자기 루트 블록을 쓰는 셰이더(입자 · 캔버스 류)는 블록이 더 짧다 — 그 끝을 넘겨 쓰지 않는다(개발 구성의 RHI.RootConstantsMismatch). 모르면 0 이다.
        const uint32 requiredDwords       = MathUtil::divideAndRoundUp<uint32>( _pDevice->getPipelineShaderInfo( pso )._rootConstantBytes, 4u );
        cache._lastLayoutRootDwords       = requiredDwords == 0 ? FramePassContext::DrawRootConstants::kDwordCount : MathUtil::min( requiredDwords, FramePassContext::DrawRootConstants::kDwordCount );
        cache._bLastLayoutReadsRootSource = requiredDwords >= FramePassContext::DrawRootConstants::kSourceDwordEnd ? SW_TRUE : SW_FALSE;
        cache._lastLayoutPSO              = pso;
    }

    bool FrameGraphExecutor::bindForDraw( FramePassContext& context, RHIPipelineStateHandle pso, RHIBufferSRVIndex materialCb,
                                          const RHITextureSRVIndex* pMaterialTextureSRV, uint32 surfaceQuarterTurns )
    {
        if ( _pDevice == nullptr || context._pCmd == nullptr )
            return false;
        SW_PROFILE_COUNT( "RT.Draw.bindForDraw", 1 ); // 그리기 묶음마다 한 번 — RT.Draw.indirectCalls 와 견주면 묶음 밖 그리기(데칼 · 후처리 · 입자) 몫이 보인다

        FramePassContext::BindingCache& cache = context._bindingCache;
        // 같은 PSO 로 연속 드로우하는 것이 흔한 패턴이라, 패스 로컬 1칸 캐시로
        // RenderPSOCache::findLayout() 의 뮤텍스 + 해시맵 조회를 매 드로우 반복하지 않게 한다.
        if ( cache._lastLayoutPSO != pso )
            rememberLayout( context, pso, _psoManager.getCache().findLayout( pso ) );

        // 그리기마다 바뀌는 값은 루트/푸시 상수로 싣는다. 커맨드 리스트에 값이 그대로 들어가므로 드로우끼리 덮어쓸 수 없고 PassCB 는 패스당 하나면 된다.
        // 그림자 타일 원소 · 첫 슬롯은 비워 둔다. 타일을 묶어 그리는 묶음만 그 뒤에 덮는다(`drawBatchGroup`). 화면 회전 수는 미리 돌린 백버퍼에 쓰는 풀스크린 그리기만 0 이 아니다.
        // 원본(SourceColor) 번호도 루트로 싣는다(binding.hlsli g_SwDrawSource). 쿠키 칸 · 이어 그린 후처리처럼 원본만 바뀌는 그리기가 PassCB 칸을 새로 잡지 않는다.
        const RHIBindlessTexture&           source = context._resourceRegistry.getTexture( EngineTextureRole::SourceColor );
        FramePassContext::DrawRootConstants root   = context._drawRoot;
        root._shadowTileEntry                      = constant::InvalidIndex::kUint32;
        root._shadowTileFirstSlot                  = 0u;
        root._surfaceQuarterTurns                  = surfaceQuarterTurns;
        root._source                               = static_cast<uint32>( source._srv );
        context._pCmd->setGraphicsRootConstants( cache._lastLayoutRootDwords, &root, 0 );

        const ShaderBindingLayout* pLayout = cache._pLastLayout;
        if ( pLayout == nullptr || pLayout->isEmpty() )
            return true; // 걸 것이 없다(버퍼 · 텍스처를 읽지 않는 셰이더. 풀스크린 정점은 그래도 루트의 화면 회전을 읽는다) — 그대로 그린다

        // 앞 드로우가 이미 올린 슬롯에 다른 값을 다시 쓰지 않는다 — GPU 가 나중에 읽는 DX12 · Vulkan 에서는 그 패스의 모든 드로우가 마지막 값을 본다
        // (데칼 여럿이 마지막 데칼의 상자로 그려졌다). 그리기마다 바뀌는 값은 모두 루트로 옮겼다. 여기서 새 슬롯을 받는 것은 한 패스 안에서 PassCB 배치가 다른
        // PSO 로 바꿔 그릴 때다(씬 배치 사이의 입자 · 지연 타일 종류 · 겹침 그리기). 그 칸을 패스마다 하나로 줄이려면 동적 오프셋이 필요하다.
        // 버전이 바뀌어도 바이트가 같으면 같은 슬롯이다. 바이트는 셰이더가 읽는 칸만 센다 — 루트에서 원본을 읽는 PSO 는 PassCB 의 원본 칸을 뺀다.
        // PSO 가 바뀌어 PassCB 배치가 달라지면 같은 값에서 다른 바이트가 나와 해시가 다르다(RHI.ConstantBufferRewrittenInFrame).
        const ShaderEngineCbPlan& passPlan      = pLayout->getEngineCbPlan( EngineConstantBuffer::Pass );
        const uint64              cbLayoutHash  = passPlan._layoutHash;
        const uint32              valuesVersion = context._passValues.getVersion();
        // 머티리얼 버퍼 번호 칸이 없는 PassCB 는 머티리얼 버퍼가 바뀌어도 바이트가 같다. 리소스 재바인딩은 등록 전체(`bindingVersion`)를 본다.
        const uint32 bindingVersion   = context._resourceRegistry.getVersion();
        const uint32 registryVersion  = passPlan._bReadsMaterialIndex ? bindingVersion : context._resourceRegistry.getNonMaterialVersion();
        const bool   bReadsRootSource = cache._bLastLayoutReadsRootSource != SW_FALSE;
        const bool   bSourceUsable    = bReadsRootSource || cache._bLastCbSkippedSource == SW_FALSE; // 원본 칸을 뺀 슬롯을 그 칸을 읽는 PSO 가 쓰면 0 을 읽는다
        const bool   bInputsSame      = cache._lastCbValuesVersion == valuesVersion && cache._lastCbRegistryVersion == registryVersion && cache._lastCbLayoutHash == cbLayoutHash;
        const bool   bVersionsSame    = bInputsSame && bSourceUsable;
        const bool   bSlotSame        = context._passCbIndex != kInvalidDescriptorIndex && cache._lastCbIndex == context._passCbIndex;
        // 올릴 수 있는 드로우만 바이트(2 KB, 0 채움)를 만든다. 올리는 바이트 · 해시 · 뺀 칸 기록은 같은 채움에서 나온다.
        const bool                              bNeedsBytes = passPlan.isEmpty() == false && ( bVersionsSame == false || bSlotSame == false );
        optional<EngineConstantRing::SlotBytes> passBytes;
        uint64                                  cbBytesHash = bVersionsSame ? cache._lastCbBytesHash : cbLayoutHash;
        if ( bNeedsBytes )
        {
            passBytes.emplace();
            const optional<EngineTextureRole> skipRole = bReadsRootSource ? optional<EngineTextureRole>{ EngineTextureRole::SourceColor } : optional<EngineTextureRole>{};
            cbBytesHash                                = ShaderParameterBinder::hashPassConstantBuffer( passPlan, context._resourceRegistry, context._passValues, skipRole, *_pDevice, context._passName, *passBytes );
        }
        const bool bBytesSame = bVersionsSame || ( cache._lastCbLayoutHash == cbLayoutHash && cache._lastCbBytesHash == cbBytesHash );
        // 버퍼의 바이트가 이미 맞나(올리기를 건너뛴다)와, 슬롯 상태까지 그대로인가(리소스 재바인딩을 건너뛴다)는 따로다. 후자는 레지스트리가 그대로이고 PSO 도 같아야 한다 —
        // 슬롯 상태는 PSO 가 바뀌거나 패스를 여는 순간 비고(`FramePassContext::BindingCache::_lastBindPSO`), 에뮬 백엔드는 원본 같은 엔진 텍스처를 레지스트리대로 칸에 건다.
        // 올려야 하면 늘 새 슬롯을 받는다 — 슬롯은 받은 문맥이 한 번만 쓴다. 문맥은 값으로 복사되므로(프레임 시드 · 패스 진입) "아직 그리지 않은 슬롯" 을 문맥으로 가를 수 없고,
        // 구간 쓰기가 그 자리에 가는 DX11(`RHICapabilities::_bConstantPageWritesInPlace`)에서는 같은 슬롯을 다시 쓰면 앞서 기록한 그리기가 뒤 값을 본다.
        const bool bCbUpToDate = bSlotSame && bBytesSame;
        if ( bCbUpToDate == false && passPlan.isEmpty() == false )
            allocatePassCb( context );
        const bool bBindUpToDate = bCbUpToDate && bVersionsSame && cache._lastBindPSO == pso && cache._lastBindRegistryVersion == bindingVersion;

        // 에뮬 백엔드의 엔진 텍스처 칸도 PSO 를 걸면 빈다 — 이 드로우가 다시 걸어야 하는 것과 같은 조건이다(예전에는 PSO 앞에서 걸어, 슬롯을 비우는 백엔드면 사라질 자리였다).
        if ( bBindUpToDate == false )
            bindEngineTextures( context );

        // 뷰 · 프레임 상수 버퍼는 그 뷰 · 프레임의 첫 패스가 한 번 올린 슬롯을 함께 건다. 이 패스가 이미 찾았으면(세대 · 배치가 같다) 표를 다시 묻지 않는다.
        ShaderParameterBinder::EngineConstantBufferSlots engineBuffers{};
        engineBuffers._passSlice                            = context._passCb;
        engineBuffers._arrIndex[EngineConstantBuffer::Pass] = context._passCbIndex;
        engineBuffers._arrIndex[EngineConstantBuffer::View] =
            resolveSharedConstantBuffer( context, *pLayout, EngineConstantBuffer::View, *context._pViewCbTable, cache._viewCbMemo );
        engineBuffers._arrIndex[EngineConstantBuffer::Frame] =
            resolveSharedConstantBuffer( context, *pLayout, EngineConstantBuffer::Frame, _state._engineCbRing.getFrameTable(), cache._frameCbMemo );
        // 셰이더가 읽는 뷰 · 프레임 버퍼를 못 걸면(배치가 칸보다 크다) 그리지 않는다 — 걸리지 않은 루트 CBV 를 읽으면 DX12 는 페이지 폴트다(바인더가 이유를 남겼다).
        for ( const EngineConstantBuffer buffer : { EngineConstantBuffer::View, EngineConstantBuffer::Frame } )
        {
            const bool bMissing = pLayout->getEngineCbPlan( buffer ).isEmpty() == false && engineBuffers._arrIndex[buffer] == kInvalidDescriptorIndex;
            if ( bMissing )
                return false;
        }

        const EngineConstantRing::SlotBytes* pUploadBytes = bCbUpToDate || passBytes.has_value() == false ? nullptr : &*passBytes;
        ShaderParameterBinder::bindGraphics( *context._pCmd, *pLayout, context._resourceRegistry, engineBuffers, materialCb,
                                             _pDevice->supportsNativeBindlessSampling(), *_pDevice, context._passName, pMaterialTextureSRV, pUploadBytes, bBindUpToDate );

        cache._lastBindPSO             = pso;
        cache._lastBindRegistryVersion = bindingVersion;
        cache._lastCbIndex             = context._passCbIndex;
        cache._lastCbValuesVersion     = valuesVersion;
        cache._lastCbRegistryVersion   = registryVersion;
        cache._lastCbLayoutHash        = cbLayoutHash;
        cache._lastCbBytesHash         = cbBytesHash;
        if ( pUploadBytes != nullptr )
            cache._bLastCbSkippedSource = bReadsRootSource ? SW_TRUE : SW_FALSE; // 재사용한 그리기는 슬롯의 내용을 바꾸지 않는다

        return true;
    }

    void FrameGraphExecutor::drawSceneMeshes( FramePassContext& context, RHIPipelineStateHandle pso, bool bTransparentPass )
    {
        if ( _pDevice == nullptr || context._pCmd == nullptr )
            return;

        if ( _state._gpuScene.isUploaded() )
        {
            drawGPUBatches( context, pso, bTransparentPass, nullptr, {} );
            return;
        }

        // 그릴 메시가 하나도 없다.
        //
        // 주의: 씬을 다시 순회하는 폴백이나 배치마다 drawInstanced 를 부르는 두 번째 드로우 루프를 두지 않는다.
        // 네 백엔드가 모두 인다이렉트 드로우를 지원하고, 경로가 둘이면 새 기능(컬링 · 정렬 · 인스턴스 애니메이션)이
        // 한쪽에만 들어가 다른 쪽이 조용히 다른 그림을 낸다.
    }

    void FrameGraphExecutor::drawTransparentQueue( FramePassContext& context, RHIPipelineStateHandle pso )
    {
        if ( _pDevice == nullptr || context._pCmd == nullptr )
            return;
        const vector<GPUTransparentParticleSlot>& listParticleSlot = findParticleSlots( *context._pView );
        if ( _state._gpuScene.isUploaded() )
        {
            drawGPUBatches( context, pso, true, &listParticleSlot, {} );
            return;
        }
        // 메시가 없으면 입자만 이 뷰의 순서로 그린다.
        drawSceneMeshes( context, pso, true );
        (void)drawParticleSlots( context, vector_reference<const GPUTransparentParticleSlot>( listParticleSlot ) );
    }

    const vector<GPUTransparentParticleSlot>& FrameGraphExecutor::findParticleSlots( const FrameViewTarget& view ) const
    {
        if ( isExtraView( view ) && view._transparentOrder._bHasParticleOrder == SW_TRUE )
            return view._transparentOrder._listParticleSlot;
        return _state._gpuScene.getParticleSlots();
    }

    const GPUMeshBatchPSO& FrameGraphExecutor::BatchDrawState::getBatchPSO( uint32 batchIndex ) const
    {
        return _pBatchPSO[_listVariant[batchIndex]];
    }

    FrameGraphExecutor::DrawGroup FrameGraphExecutor::countDrawGroup( const BatchDrawState& state, uint32 orderIndex, bool bDrawsParticles ) const
    {
        const uint32 batchCount = static_cast<uint32>( state._listBatch.size() );
        const uint32 batchIndex = ( state._pListOrder != nullptr ) ? ( *state._pListOrder )[orderIndex] : orderIndex;
        uint32       groupCount = 1;
        while ( orderIndex + groupCount < batchCount )
        {
            if ( state._bMerge == false )
                return DrawGroup{ groupCount, DrawGroupBreak::NoMultiDraw };
            const uint32 nextBatchIndex = ( state._pListOrder != nullptr ) ? ( *state._pListOrder )[orderIndex + groupCount] : orderIndex + groupCount;
            // 다음 입자의 자리가 묶음 안에 들면 멀티 드로우 묶음을 그 자리에서 끊는다.
            const bool bParticleInside = bDrawsParticles && state._particleSlotCursor < state._listParticleSlot.size() &&
                                         state._listParticleSlot[state._particleSlotCursor]._drawPosition <= orderIndex + groupCount;
            if ( bParticleInside )
                return DrawGroup{ groupCount, DrawGroupBreak::Particle };
            // 다음 배치를 읽는 판정은 번호가 이어질 때만 한다
            if ( nextBatchIndex != batchIndex + groupCount )
                return DrawGroup{ groupCount, DrawGroupBreak::NotContiguous };
            const bool           bNextExcluded = FrameGraphExecutorInternal::shouldDrawCasterBatch( state._casterFilter, state._listBatch[nextBatchIndex] ) == false ||
                                                 shouldDrawHighlightBatch( state._highlightStyleFilter, state._listBatch[nextBatchIndex] ) == false;
            const DrawGroupBreak groupBreak    = bNextExcluded ? DrawGroupBreak::Excluded : findDrawGroupBreak( state, batchIndex, nextBatchIndex );
            if ( groupBreak != DrawGroupBreak::None )
                return DrawGroup{ groupCount, groupBreak };
            ++groupCount;
        }
        return DrawGroup{ groupCount, DrawGroupBreak::None };
    }

    void FrameGraphExecutor::drawBatchRound( FramePassContext& context, BatchDrawState& inoutState, bool bDrawsParticles )
    {
        const uint32 batchCount = static_cast<uint32>( inoutState._listBatch.size() );
        uint32       orderIndex{ 0 };
        while ( orderIndex < batchCount )
        {
            if ( bDrawsParticles && drawParticleRun( context, inoutState._listParticleSlot, inoutState._particleSlotCursor, orderIndex ) )
            {
                inoutState._boundPSO          = nullptr;
                inoutState._boundVertexBuffer = nullptr;
            }
            const uint32               batchIndex       = ( inoutState._pListOrder != nullptr ) ? ( *inoutState._pListOrder )[orderIndex] : orderIndex;
            const GPUMeshBatch&        head             = inoutState._listBatch[batchIndex];
            const GPUMeshBatchBinding& headBinding      = inoutState._listBinding[batchIndex];
            const bool                 bHeadNotDrawable = headBinding.hasGeometry() == false || head.hasDrawSlots() == false || shouldDrawBatchInPass( *inoutState._pMaterialFilter, head, headBinding ) == false ||
                                                          FrameGraphExecutorInternal::shouldDrawCasterBatch( inoutState._casterFilter, head ) == false || shouldDrawHighlightBatch( inoutState._highlightStyleFilter, head ) == false;
            if ( bHeadNotDrawable )
            {
                ++orderIndex;
                continue;
            }
            const DrawGroup group = countDrawGroup( inoutState, orderIndex, bDrawsParticles );
            // 이 패스의 뷰가 만든 인자를 쓴다. 그림자 패스가 메인 카메라 인자를 쓰면 화면 밖에서
            // 화면 안으로 그림자를 드리우는 물체가 사라진다.
            if ( drawBatchGroup( context, inoutState, batchIndex, group ) )
                ++inoutState._drawCallCount;
            orderIndex += group._count;
        }
    }

    void FrameGraphExecutor::drawGPUBatches( FramePassContext& context, RHIPipelineStateHandle pso, bool bTransparentPass, const vector<GPUTransparentParticleSlot>* pListParticleSlot,
                                             vector_reference<const ShadowTileRef> listShadowTile )
    {
        SW_PROFILE_SCOPE( "RT.Draw.gpuBatches" );

        // 패스 PSO 가 없으면(셋업이 만들지 못하고 알렸다) 앞서 묶인 파이프라인으로 대신 그리지 않는다.
        const bool bCannotDraw = _pDevice == nullptr || context._pCmd == nullptr || _state._gpuScene.isUploaded() == false || pso == nullptr;
        if ( bCannotDraw )
            return;
        // GPU 가 개수를 맡은 업로드인데 이번 프레임 컬링이 돌지 않았으면 인자는 지난 프레임의 가시 구간 것이고 거는 목록은 차례 목록이라 서로 맞지 않는다. 그리지 않는다.
        // 컬링하지 못할 조건은 업로드 앞에서 CPU 개수 길로 보내므로(`FrameGPUCulling::canGenerateCommandsOnGPU` · `GPUScene::hasAllCullViewBuffers`) 여기 닿는 것은 파이프라인 선언 오류뿐이다.
        if ( _state._gpuScene.isIndirectCountGPUFilled() && _gpuCulling.isGPUCullingActive() == false )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.SceneDrawWithoutCulling",
                                  "Pass '%#' draws scene batches with GPU-filled indirect counts, but GPU culling did not run this frame - the batches are not drawn", context._passName );
            _drawCounters.addFailedBatch();
            return;
        }

        context.setPipeline( pso );

        // 모든 백엔드의 VS 가 인스턴스 구조 버퍼(g_SwInstances, t4)를 읽는다. 드로우마다 g_World 를 쓰는 폴백 경로는 없다.
        if ( _state._gpuScene.getInstanceBuffer()._srv != kInvalidDescriptorIndex )
            registerInstanceBuffer( context );

        // `_boundPSO` 는 0 으로 둔다 — 첫 묶음이 제 PSO 를 걸면서 슬롯 1(인스턴스 슬롯 스트림)을 함께 건다(`drawBatchGroup`). 위에서 건 패스 PSO 를 적어 두면
        // 배치 PSO 가 패스 PSO 그대로인 묶음(패스 셰이더로 그리는 깊이 패스, `MaterialPSOVariantManager` 의 `makeFromPass`)이 슬롯 1 없이 그려진다.
        BatchDrawState state{};
        state._listShadowTile = listShadowTile;
        state._casterFilter   = context._shadowCasterFilter;
        state._listBatch      = bTransparentPass ? _state._gpuScene.getTransparentBatches() : _state._gpuScene.getOpaqueBatches();
        state._listBinding    = bTransparentPass ? _state._gpuScene.getTransparentBatchBindings() : _state._gpuScene.getOpaqueBatchBindings();
        SW_ASSERT( state._listBinding.size() == state._listBatch.size() );
        // 시간만 보면 무엇이 비싼지 알 수 없다. 배치가 몇 개로 묶였는지가 해석의 전제다.
        SW_PROFILE_COUNT( ProfileKey::kDrawGPUBatchCount.c_str(), state._listBatch.size() );

        // 간접 인자 슬롯은 업로드 순서대로 불투명 다음 투명으로 놓인다.
        state._batchOffset = bTransparentPass ? static_cast<uint32>( _state._gpuScene.getOpaqueBatches().size() ) : 0u;

        // 같은 PSO · 정점 버퍼 · 머티리얼(버퍼 · CB · 에뮬 텍스처 칸 · 원소 수)의 연속 배치는 drawIndexedIndirect 한 번(멀티 드로우)이다. 배치마다
        // 다른 값은 배치 표(g_SwBatches)와 인스턴스 슬롯 스트림(슬롯 1)이 준다. 간접 인자의 startInstance 가 배치 시작이라 입력
        // 어셈블러가 인스턴스마다 자기 전역 자리를 넘기고, 정점은 그 인스턴스의 meshBatchIndex 로 표를 읽는다. 드로우 ID 도 루트
        // 상수 주입도 없다(DX12 커맨드 시그니처에 루트 상수를 넣으면 ExecuteIndirect 가 두 배 느려진다. 실측이다). 멀티 드로우가 없는
        // 백엔드(DX11)는 하나씩 부른다. 드로우 루프의 비용은 호출 수라, 배치가 많은 씬에서는 RT 프레임의 큰 몫이 된다.
        state._bMerge = isDrawMergeEnabled() && _pDevice->getCapabilities()._bMultiDrawIndirect != SW_FALSE;
        // 패스가 머티리얼로 배치를 거르면(메시 외곽선 — 외곽선을 켠 머티리얼만) 그 밖의 배치는 그리지도 묶지도 않는다. 거르기는 패스 서술의 것이다(서술이 없는 그리기는 표의 기본값).
        state._passType        = context._passType;
        state._pMaterialFilter = context._pPassDesc != nullptr ? &context._pPassDesc->_resolvedMaterialFilter : &RenderPassTypeInfo::find( context._passType ).getDefaultMaterialFilter();
        // 강조 패스는 자기 방식의 인스턴스가 있는 배치만 그린다(언리얼 CustomDepth 처럼 그 플래그의 프리미티브만). 나머지 배치의 간접 인자는 내지 않는다.
        state._highlightStyleFilter = RenderPassTypeInfo::find( context._passType ).getHighlightStyleMask();

        state._argsBuffer = _state._gpuScene.getCullArgs()._buffer;
        state._argsBase   = _state._gpuScene.getCullLayout().getArgsBase( context._cullViewIndex );
        // 추가 뷰의 투명 패스는 그 뷰의 순서로 배치를 돈다(GPUViewTransparentOrder). 묶기는 그 순서에서 이웃이고 번호도 이어진 것만 — 간접 인자는 번호 순으로 놓여 있다.
        const FrameViewTarget& view           = *context._pView;
        const bool             bExtraView     = isExtraView( view );
        const bool             bUsesViewOrder = bTransparentPass && bExtraView && view._transparentOrder._listBatchOrder.size() == state._listBatch.size();
        if ( bUsesViewOrder )
            state._pListOrder = &view._transparentOrder._listBatchOrder;
        // 인스턴스 슬롯 스트림(슬롯 1). 씬 드로우는 모두 이 스트림에서 자기 자리를 읽는다 — PSO 를 걸 때마다 메시 스트림과 함께 다시 건다(drawBatchGroup).
        // 컬링 없는 백엔드의 추가 뷰는 꼬리를 그 뷰 순서로 다시 놓은 자기 스트림을 쓴다(GPU 정렬 백엔드는 늘 공용 스트림).
        state._slotStream = ( bExtraView && view._transparentOrder._bUsesInstanceSlotStream == SW_TRUE ) ? view._transparentOrder._instanceSlotStream._buffer : _state._gpuScene.getInstanceSlotStream();
        // 투명 큐의 입자는 배치 순서의 자기 자리(`GPUTransparentParticleSlot::_drawPosition`) 앞에 끼운다. 입자 그리기가 PSO 를 바꾸므로
        // 메시로 돌아올 때 PSO 와 정점 스트림을 다시 건다(drawBatchRound 가 걸린 PSO 를 잊고, `drawParticleRun` 이 에뮬 텍스처 슬롯을 다시 건다).
        if ( pListParticleSlot != nullptr )
            state._listParticleSlot = vector_reference<const GPUTransparentParticleSlot>( *pListParticleSlot );

        // 겹침 모드(ShadedWireframe)는 배치를 두 번 그린다 — Lit PSO 로 한 번, 그 모드의 PSO(선 · 깊이 바이어스)로 한 번. 입자는 첫 번째에만 끼운다.
        // 보기 모드는 이 패스가 그리는 뷰의 설정이다(씬 뷰만 ShadedWireframe 이고 게임 뷰는 Lit 일 수 있다).
        const RenderViewMode viewMode       = view._settings._viewMode;
        const bool           bOverlayDraw   = RenderViewModeInfo::find( viewMode )._bOverlay && RenderPassTypeInfo::find( state._passType ).shouldApplyViewMode();
        const RenderViewMode arrDrawMode[]  = { bOverlayDraw ? RenderViewMode::Lit : viewMode, viewMode };
        const uint32         drawRoundCount = bOverlayDraw ? 2u : 1u;
        // meshlet 인자는 뒷면 컬링으로 그릴 때만 쓴다 — 원뿔 판정이 뒷면 삼각형을 뺀다(앞면 컬링 외곽선 · 컬 없는 보기 모드는 배치 인자).
        // 인자가 있는 컬링 슬롯(주 시점 · 태양 캐스케이드)인지는 그리는 자리마다 본다(`findMeshletArgsBase` — 그림자 타일은 타일마다 슬롯이 다르다).
        const bool bBackCulledPass = context._pPassDesc != nullptr && context._pPassDesc->_cullMode == CullMode::Back;
        const bool bMeshletPass    = bTransparentPass == false && bBackCulledPass && _gpuCulling.hasMeshletDrawArgs();
        for ( uint32 drawRound = 0; drawRound < drawRoundCount; ++drawRound )
        {
            state._bMeshletDraws = bMeshletPass && arrDrawMode[drawRound] == RenderViewMode::Lit;
            if ( _psoManager.tryGetBatchPSORow( pso, bTransparentPass, arrDrawMode[drawRound], state._pBatchPSO, state._listVariant ) == false )
            {
                SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.NoBatchPSORow", "Pass '%#' draws scene batches with a PSO that the frame PSO table does not have (view mode %#) - the batches are not drawn", context._passName,
                                      EnumNameCache::getEnumName( arrDrawMode[drawRound] ) );
                _drawCounters.addFailedBatch();
                continue;
            }
            SW_ASSERT( state._listVariant.size() == state._listBatch.size() );
            drawBatchRound( context, state, drawRound == 0 );
        }
        // 모든 배치보다 가까운 입자(자리 = 배치 수)를 마저 그린다.
        (void)drawParticleRun( context, state._listParticleSlot, state._particleSlotCursor, MathUtil::kMaxUInt32 );
        SW_PROFILE_COUNT( ProfileKey::kDrawIndirectCalls.c_str(), state._drawCallCount );
    }

    DrawGroupBreak FrameGraphExecutor::findDrawGroupBreak( const BatchDrawState& state, uint32 headIndex, uint32 otherIndex ) const
    {
        const GPUMeshBatch&        other                  = state._listBatch[otherIndex];
        const GPUMeshBatchBinding& otherBinding           = state._listBinding[otherIndex];
        const GPUMeshBatchBinding& headBinding            = state._listBinding[headIndex];
        const bool                 bOtherBatchNotDrawable = otherBinding.hasGeometry() == false || other.hasDrawSlots() == false || shouldDrawBatchInPass( *state._pMaterialFilter, other, otherBinding ) == false;
        if ( bOtherBatchNotDrawable )
            return DrawGroupBreak::Excluded;
        // meshlet 인자로 그리는 배치는 자기 개수 버퍼 드로우 하나다.
        const bool bMeshletBatch = headBinding._meshletJob != constant::InvalidIndex::kUint32 || otherBinding._meshletJob != constant::InvalidIndex::kUint32;
        if ( state._bMeshletDraws && bMeshletBatch )
            return DrawGroupBreak::Meshlet;
        // 정점 · 인덱스 버퍼는 짝이다(풀의 둘, 아니면 메시의 둘) — 정점 버퍼가 같으면 인덱스 버퍼도 같다.
        const GPUMeshBatchPSO& headPSO  = state.getBatchPSO( headIndex );
        const GPUMeshBatchPSO& otherPSO = state.getBatchPSO( otherIndex );
        // 상태도 같아야 한다 — 직전 변형으로 그리는 묶음이 다 된 묶음에 섞이면 기다리는 수에서 빠진다.
        const bool bSamePSO = otherPSO._pso == headPSO._pso && otherPSO._state == headPSO._state && otherPSO._bBaseFallback == headPSO._bBaseFallback;
        if ( bSamePSO == false )
            return DrawGroupBreak::Pipeline;
        if ( otherBinding._vertexBuffer != headBinding._vertexBuffer )
            return DrawGroupBreak::VertexBuffer;
        // 머티리얼을 읽지 않는 셰이더(깊이 · 그림자의 불투명 변형)는 머티리얼이 병합 키가 아니다.
        if ( headPSO._pLayout != nullptr && headPSO._pLayout->usesMaterialData() == false )
            return DrawGroupBreak::None;
        // 머티리얼 CB 는 그 슬롯을 실제로 거는 셰이더에서만 병합 키다(`GPUMeshBatchBinding::findMaterialBindingBreak`).
        const bool bMaterialCbIsKey = otherBinding._materialCb != headBinding._materialCb && headPSO._pLayout != nullptr && headPSO._pLayout->usesMaterialCb();
        return GPUMeshBatchBinding::findMaterialBindingBreak( headBinding, otherBinding, bMaterialCbIsKey );
    }

    bool FrameGraphExecutor::drawBatchGroup( FramePassContext& context, BatchDrawState& inoutState, uint32 headIndex, const DrawGroup& group )
    {
        const uint32 groupCount = group._count;
        // 이 머티리얼의 퍼뮤테이션으로 그린다. 주의: 패스 PSO 하나로 모두 그리면 머티리얼이 선언한
        // 정적 스위치(유리의 MATERIAL_BLEND_TRANSLUCENT 같은)가 쿠킹되기만 하고 한 번도 걸리지 않는다.
        // 표는 기록 전에 다 풀렸다(`FramePSOManager::populateBatchPSOTable`). 여기서는 읽기만 한다.
        const GPUMeshBatch&          head          = inoutState._listBatch[headIndex];
        const GPUMeshBatchBinding&   headBinding   = inoutState._listBinding[headIndex];
        const uint32                 argumentIndex = inoutState._batchOffset + headIndex;
        const GPUMeshBatchPSO&       headPSO       = inoutState.getBatchPSO( headIndex );
        const RHIPipelineStateHandle batchPSO      = headPSO._pso;
        // 변형을 만드는 중이면 이번 프레임은 빠지거나(PSO 0) 직전 변형으로 그려진다.
        if ( headPSO._state == AsyncLoadState::Pending && batchPSO == nullptr )
        {
            SW_PROFILE_COUNT( "RT.PSO.pendingBatches", 1 );
            _drawCounters.addPendingBatch();
        }
        else if ( headPSO._state == AsyncLoadState::Pending )
        {
            _drawCounters.addFallbackBatch( headPSO._bBaseFallback != SW_FALSE );
        }
        else if ( batchPSO == nullptr )
        {
            _drawCounters.addFailedBatch(); // 만들지 못했다 — 오류는 만들 때 남겼다
        }
        // 변형이 없는 묶음(0)은 그리지 않는다 — 앞 묶음의 PSO 로 그리면 틀린 그림이다.
        if ( batchPSO == nullptr )
            return false;
        if ( context._bindingCache._lastLayoutPSO != batchPSO )
            rememberLayout( context, batchPSO, headPSO._pLayout ); // 바인더 · 머티리얼 버퍼 검사가 저장소(뮤텍스)를 묻지 않는다
        if ( batchPSO != inoutState._boundPSO )
        {
            context.setPipeline( batchPSO ); // 정점 슬롯을 비운다 — 스트림은 아래에서 다시 건다
            inoutState._boundPSO          = batchPSO;
            inoutState._boundVertexBuffer = nullptr;
            if ( inoutState._slotStream != nullptr )
                context._pCmd->setVertexBuffer( constant::render::kInstanceSlotStreamSlot, inoutState._slotStream, constant::render::kInstanceSlotStreamStride, 0 );
        }
        // 정점 · 인덱스 풀 하나라 PSO 가 그대로면 다시 걸지 않는다. 풀 밖 메시(예산 초과)만 자기 버퍼를 건다. 둘은 짝이라 정점 버퍼로만 바뀜을 본다.
        if ( headBinding._vertexBuffer != inoutState._boundVertexBuffer )
        {
            RHIMeshVertexStreams::bind( *context._pCmd, headBinding._vertexBuffer, headBinding._attributeOffset, head._mesh->getVertexFormat() );
            // 위치만 쓰는 깊이 PSO 는 같은 자리의 깊이 전용 인덱스를 건다. PSO 가 바뀌면 위에서 정점 버퍼를 잊으므로 인덱스 버퍼도 늘 다시 건다.
            context._pCmd->setIndexBuffer( headPSO._bPositionOnly != SW_FALSE ? headBinding._depthIndexBuffer : headBinding._indexBuffer, headBinding._indexStride, 0 );
            inoutState._boundVertexBuffer = headBinding._vertexBuffer;
        }

        // 루트 상수 = { 머티리얼 원소 수 }. 그룹 안에서 같다(머티리얼 버퍼가 같은 배치만 묶인다 — `findMaterialBindingBreak`).
        if ( registerMaterialBuffer( context, headBinding, batchPSO ) == false )
        {
            _drawCounters.addFailedBatch();
            return false;
        }
        // 네이티브 bindless 는 배치 텍스처 칸이 비어 있다(번호는 머티리얼 원소에 있고, 생존 검사는 GPUScene::upload 가 한다).
        const RHITextureSRVIndex* pEmulatedTextureSRV = _pDevice->supportsNativeBindlessSampling() ? nullptr : headBinding._emulatedMaterialTextures._arrSRV;
        if ( bindForDraw( context, batchPSO, headBinding._materialCb, pEmulatedTextureSRV ) == false )
            return false;
        // 프레임 디버거의 멈춤 지점 뒤 드로우는 내지 않는다. 드로우마다 도는 자리라 기록을 켠 프레임만 표를 부르고, 검사를 끈 구성(배포 · 벤치)에는 컴파일하지 않는다.
        if constexpr ( build::kDoChecks )
        {
            bool bIssueDraw = true;
            if ( isRecordingDraws( context ) )
                SW_DEV_CALL( _renderFrame, onDrawGroup( RenderDrawGroupParams{ _state._gpuScene, context._passName, headPSO, inoutState._listBatch.subspan( headIndex, groupCount ), group._break }, bIssueDraw ) );
            if ( bIssueDraw == false )
                return false;
        }
        // meshlet 이 맡은 배치는 컬링 슬롯의 meshlet 인자가 있으면 그것으로, 없으면 배치 인자로 그린다.
        const bool bMeshletBatch = inoutState._bMeshletDraws && headBinding._meshletJob != constant::InvalidIndex::kUint32;
        if ( inoutState._listShadowTile.empty() )
        {
            if ( bMeshletBatch && drawMeshletArgs( context, inoutState._argsBuffer, context._cullViewIndex, headBinding._meshletJob ) )
                return true;
            drawGroupArgs( context, inoutState._argsBuffer, inoutState._argsBase, argumentIndex, groupCount );
            return true;
        }
        // 묶어 그리는 그림자 타일 — 바인딩은 위에서 한 번이고, 타일마다 칸 뷰포트 · 타일 원소(루트 상수 1 · 2 칸, binding.hlsli g_SwShadowTileEntry) · 그 타일 슬롯의 인자만 바꾼다.
        const GPUCullLayout& layout = _state._gpuScene.getCullLayout();
        for ( const ShadowTileRef& tile : inoutState._listShadowTile )
        {
            const ShadowAtlasCell& cell = tile._pTile->_cell;
            context._pCmd->setViewport( FrameGraphExecutorInternal::makeCellViewport( cell._x, cell._y, cell._size ) );
            const uint32 arrTileRootConstant[] = { tile._tileView, tile._cullSlot };
            context._pCmd->setGraphicsRootConstants( static_cast<uint32>( sizeof( arrTileRootConstant ) / sizeof( arrTileRootConstant[0] ) ), arrTileRootConstant, kShadowTileRootConstantOffset );
            if ( bMeshletBatch == false || drawMeshletArgs( context, inoutState._argsBuffer, tile._cullSlot, headBinding._meshletJob ) == false )
                drawGroupArgs( context, inoutState._argsBuffer, layout.getArgsBase( tile._cullSlot ), argumentIndex, groupCount );
        }
        inoutState._drawCallCount += static_cast<uint32>( inoutState._listShadowTile.size() ) - 1u; // 부르는 쪽이 묶음마다 하나를 센다
        return true;
    }

    bool FrameGraphExecutor::drawMeshletArgs( FramePassContext& context, RHIBufferHandle argsBuffer, uint32 cullSlot, uint32 jobIndex )
    {
        const optional<uint32> argsBase = _gpuCulling.findMeshletArgsBase( cullSlot );
        if ( argsBase.has_value() == false )
            return false;
        // 개수 원소 하나 + 모은 (인스턴스 × meshlet) 인자가 meshlet 구간에 있다(`GPUMeshletCulling`).
        constexpr uint32                  kStride      = static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) );
        const GPUMeshletCulling::DrawJob& job          = _state._gpuScene.getMeshletCulling().getJobs()[jobIndex];
        const uint32                      countElement = *argsBase + job._argsOffset;
        context._pCmd->drawIndexedIndirect( argsBuffer, ( countElement + 1u ) * kStride, job.getMaxDrawCount(), argsBuffer, countElement * kStride );
        _drawCounters.addMeshletDraw( cullSlot == _state.getMainView()._cullSlot );
        return true;
    }

    void FrameGraphExecutor::drawGroupArgs( FramePassContext& context, RHIBufferHandle argsBuffer, uint32 argsBase, uint32 firstArgument, uint32 groupCount ) const
    {
        constexpr uint32 kStride = static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) );
        const GPUScene&  scene   = _state._gpuScene;
        // 묶음이 압축 구간으로 빈틈없이 나뉘면 구간마다 살아남은 인자만 개수 버퍼로 그린다 — 아니면(구간 밖 배치가 섞였거나 패스가 더 잘게 끊었다) 원래 인자를 그대로 그린다.
        if ( scene.hasCompactSegments() == false || GPUScene::isCompactSegmentSpan( scene.getCompactSegmentCounts(), firstArgument, groupCount ) == false )
        {
            context._pCmd->drawIndexedIndirect( argsBuffer, ( argsBase + firstArgument ) * kStride, groupCount, nullptr, 0 );
            return;
        }
        for ( uint32 head = firstArgument; head < firstArgument + groupCount; head += scene.getCompactSegmentCounts()[head] )
        {
            context._pCmd->drawIndexedIndirect( argsBuffer, ( argsBase + scene.getCompactArgsElement( head ) ) * kStride, scene.getCompactSegmentCounts()[head], argsBuffer,
                                                ( argsBase + scene.getCompactCountElement( head ) ) * kStride );
        }
    }

    bool FrameGraphExecutor::drawParticleRun( FramePassContext& context, vector_reference<const GPUTransparentParticleSlot> listSlot, uint32& inoutCursor, uint32 position )
    {
        uint32 slotEnd = inoutCursor;
        while ( slotEnd < listSlot.size() && listSlot[slotEnd]._drawPosition <= position )
        {
            ++slotEnd;
        }
        if ( slotEnd == inoutCursor )
            return false;
        const vector_reference<const GPUTransparentParticleSlot> listRun = listSlot.subspan( inoutCursor, slotEnd - inoutCursor );
        inoutCursor                                                      = slotEnd;
        return drawParticleSlots( context, listRun );
    }

    bool FrameGraphExecutor::drawParticleSlots( FramePassContext& context, vector_reference<const GPUTransparentParticleSlot> listSlot )
    {
        const vector<GPUParticleBatch>& listBatch   = _state._gpuScene.getParticleBatches();
        const RHIPipelineStateHandle    pso         = _state._particleRenderer.findPSO( _psoManager );
        const bool                      bCannotDraw = _pDevice == nullptr || context._pCmd == nullptr || listBatch.empty() || listSlot.empty() || pso == nullptr;
        if ( bCannotDraw )
            return false;
        // 정점은 셰이더가 SV_VertexID 로 만든다 — PSO 의 입력 레이아웃이 비어 정점 버퍼를 걸지 않는다.
        context.setPipeline( pso );
        // 엔진 상수 버퍼(ViewCB 의 g_ViewProj · g_InvViewProj)를 건다. 입자 버퍼 · 텍스처 · 루트 상수는 그 뒤에 입자 렌더러가 건다.
        if ( bindForDraw( context, pso, kInvalidDescriptorIndex ) == false )
            return false;
        (void)_state._particleRenderer.drawBatches( *context._pCmd, listBatch, listSlot, _state._gpuScene.getCullSlotVisibility( context._cullViewIndex ) );
        return true;
    }

    void FrameGraphExecutor::drawLightCookieAtlas()
    {
        const vector<LightCookieAtlas::CellDraw>& listDraw       = _state._cookieAtlas.getPendingDraws();
        const Texture2D*                          pAtlas         = _state._cookieAtlas.findAtlas();
        const RHIPipelineStateHandle              pso            = _state._cookieAtlas.getCellPSO(); // 셋업이 청했다(`LightCookieAtlas::ensurePSO`). 없으면 그릴 칸도 없다
        const bool                                bNothingToDraw = listDraw.empty() || pAtlas == nullptr || _pDevice == nullptr || _pCmd == nullptr;
        if ( bNothingToDraw )
        {
            _state._cookieAtlas.clearPendingDraws();
            return;
        }

        // 상태 전이는 렌더 패스 밖에서 — 쿠키는 읽기, 아틀라스는 그리기.
        for ( const LightCookieAtlas::CellDraw& draw : listDraw )
        {
            _pCmd->transitionTextureToShaderRead( draw._pTexture->getHandle() );
        }
        _pCmd->transitionTextureToRenderTarget( pAtlas->getHandle() );

        // 다른 칸은 지난 프레임에 그린 그대로다
        _pCmd->beginRenderPass( RHIRenderPassBeginInfo::color( pAtlas->getHandle(), RHIRenderPassLoadOp::Load ).setExtent( RHIPhysicalExtent{ shaderslot::kLightCookieAtlasSize, shaderslot::kLightCookieAtlasSize } ) );

        // 칸마다 뷰포트를 그 칸으로 잡고 쿠키를 원본(SourceColor)으로 걸어 블릿한다. 원본 번호는 루트 상수라(g_SwDrawSource) PassCB 칸은 이 패스에 하나다.
        FramePassContext& context = _scratchPassContext;
        context                   = _state._frameContext;
        context._pCmd             = _pCmd;
        for ( const LightCookieAtlas::CellDraw& draw : listDraw )
        {
            uint32 cellX{ 0 };
            uint32 cellY{ 0 };
            uint32 cellSize{ 0 };
            LightCookieAtlas::computeCellRect( draw._cell, cellX, cellY, cellSize );
            _pCmd->setViewport( FrameGraphExecutorInternal::makeCellViewport( cellX, cellY, cellSize ) );
            context._resourceRegistry.reset();
            context._resourceRegistry.registerTexture( EngineTextureRole::SourceColor, draw._pTexture->getHandle(), draw._pTexture->getSRV() );
            drawFullscreen( context, pso );
        }
        _pCmd->endRenderPass();
        _pCmd->transitionTextureToShaderRead( pAtlas->getHandle() );
        _state._cookieAtlas.clearPendingDraws();
    }

    void FrameGraphExecutor::drawTextureLayerBakes()
    {
        const bool bNoCommandList = _pDevice == nullptr || _pCmd == nullptr;
        if ( bNoCommandList || engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return;
        TextureCache&                   textures = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        TextureLayerBakeQueue&          bakes    = textures.getLayerBakes();
        vector<TextureLayerBakeRequest> listRequest;
        bakes.take( listRequest );
        if ( listRequest.empty() )
            return;
        SW_PROFILE_SCOPE( "RT.LayerBake" );
        // 텍스처 칸을 루트 상수로 채운다 — 네이티브 bindless 는 전역 번호, 에뮬 백엔드는 머티리얼 칸에 걸고 그 서수(캔버스와 같은 길).
        const auto bindTexture = [this]( const Texture2D* pTexture, uint32 slot, uint32& outRoot )
        {
            outRoot = pTexture != nullptr ? Texture2D::bindMaterialTexture( *_pCmd, pTexture->getSRV(), slot, pTexture ) : constant::InvalidIndex::kUint32;
        };
        const auto findReady = [&textures]( const string& path ) -> const Texture2D*
        {
            const Texture2D* pTexture = path.empty() ? nullptr : textures.find( path );
            return pTexture != nullptr && pTexture->isRHIValid() ? pTexture : nullptr;
        };

        for ( TextureLayerBakeRequest& request : listRequest )
        {
            if ( textures.find( request._albedoTarget ) == nullptr )
                continue; // 고른 뒤에 요청한 쪽이 결과를 놓았다 — 그릴 곳이 없다
            // [0] 작업 타깃 · [1] 결과 타깃, 각 (알베도, 표면).
            const Texture2D* arrTarget[2][2] = {
                {findReady( request._albedoScratch ), findReady( request._surfaceScratch )},
                { findReady( request._albedoTarget ),  findReady( request._surfaceTarget )}
            };
            const Texture2D* pBase        = findReady( request._base );
            bool             bInputsReady = pBase != nullptr && arrTarget[1][0] != nullptr && arrTarget[1][1] != nullptr;
            bInputsReady                  = bInputsReady && ( request.getDrawCount() < 2u || ( arrTarget[0][0] != nullptr && arrTarget[0][1] != nullptr ) );
            for ( const TextureLayerBakeLayer& layer : request._listLayer )
            {
                bInputsReady = bInputsReady && findReady( layer._mask ) != nullptr && ( layer._smear.empty() || findReady( layer._smear ) != nullptr );
            }
            if ( bInputsReady == false )
            {
                bakes.defer( std::move( request ) ); // 읽는 중이거나 디바이스 교체로 다시 만드는 중 — 다음 프레임에 다시
                continue;
            }
            const RenderPSOCache::PSOLookup bake = _psoManager.requestGlobalPSO( TextureLayerBakeRequest::makePSODesc( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._shaderLayerBake.get(), arrTarget[1][0]->getFormat() ), "UV layer bake" );
            const RHIPipelineStateHandle    pso  = bake._pso;
            if ( pso == nullptr )
            {
                if ( bake._state == AsyncLoadState::Pending )
                    bakes.defer( std::move( request ) ); // 만드는 중 — 다음 프레임에 다시
                continue;                                // 못 만든 까닭은 PSO 관리자가 남겼다
            }

            const uint32     width          = arrTarget[1][0]->getWidth();
            const uint32     height         = arrTarget[1][0]->getHeight();
            const Texture2D* pSourceAlbedo  = pBase;
            const Texture2D* pSourceSurface = nullptr;
            for ( uint32 drawIndex = 0; drawIndex < request.getDrawCount(); ++drawIndex )
            {
                const uint32                 targetSet = request.writesResult( drawIndex ) ? 1u : 0u;
                const TextureLayerBakeLayer* pLayer    = request._listLayer.empty() ? nullptr : &request._listLayer[drawIndex];
                const Texture2D*             pMask     = pLayer != nullptr ? findReady( pLayer->_mask ) : nullptr;
                const Texture2D*             pSmear    = pLayer != nullptr ? findReady( pLayer->_smear ) : nullptr;
                // 상태 전이는 렌더 패스 밖에서 — 읽는 것은 읽기, 이번 타깃은 그리기.
                const Texture2D* const arrRead[TextureLayerBakeConstants::kTextureCount] = { pSourceAlbedo, pSourceSurface, pMask, pSmear };
                for ( const Texture2D* pRead : arrRead )
                {
                    if ( pRead != nullptr )
                        _pCmd->transitionTextureToShaderRead( pRead->getHandle() );
                }
                _pCmd->transitionTextureToRenderTarget( arrTarget[targetSet][0]->getHandle() );
                _pCmd->transitionTextureToRenderTarget( arrTarget[targetSet][1]->getHandle() );

                // 전체 화면이 모든 픽셀을 덮는다. 뷰포트 · 가위는 패스가 연 크기 그대로다.
                const RHIRenderPassBeginInfo::ColorTarget arrColor[2] = {
                    RHIRenderPassBeginInfo::ColorTarget{arrTarget[targetSet][0]->getHandle(), RHIRenderPassLoadOp::DontCare},
                    RHIRenderPassBeginInfo::ColorTarget{arrTarget[targetSet][1]->getHandle(), RHIRenderPassLoadOp::DontCare},
                };
                _pCmd->beginRenderPass( RHIRenderPassBeginInfo::colors( arrColor, 2 ).setExtent( RHIPhysicalExtent{ width, height } ) );
                _pCmd->setPipelineState( pso );
                // setPipelineState 가 슬롯 상태를 비운다 — 텍스처는 PSO 뒤에 건다.
                TextureLayerBakeConstants constants{};
                if ( pLayer != nullptr )
                    constants.packLayer( *pLayer );
                for ( uint32 slot = 0; slot < TextureLayerBakeConstants::kTextureCount; ++slot )
                {
                    bindTexture( arrRead[slot], slot, constants.getTextureSlot( slot ) );
                }
                static_assert( sizeof( constants._arrDword ) == shaderslot::GPUStructSize::findBytes( "engine/shaders/post/layer_bake.hlsl", shaderslot::cbname::kRootConstants ),
                               "layer_bake.hlsl 의 루트 상수와 크기가 같아야 한다(shaderslot::kArrGPUStructSize)" );
                _pCmd->setGraphicsRootConstants( TextureLayerBakeConstants::kRootDwordCount, constants._arrDword, 0 );
                _pCmd->draw( 3, 0 );
                _pCmd->endRenderPass();
                pSourceAlbedo  = arrTarget[targetSet][0];
                pSourceSurface = arrTarget[targetSet][1];
            }
            // 결과는 머티리얼이 읽는다 — 읽기 상태로 둔다.
            _pCmd->transitionTextureToShaderRead( arrTarget[1][0]->getHandle() );
            _pCmd->transitionTextureToShaderRead( arrTarget[1][1]->getHandle() );
            bakes.recordBaked( request._albedoTarget );
        }
    }

    void FrameGraphExecutor::drawFullscreen( FramePassContext& context, RHIPipelineStateHandle pso, uint32 quarterTurns, const RHITextureSRVIndex* pMaterialTextureSRV, RHIBufferSRVIndex passBuffer )
    {
        // PSO 가 없으면 그리지 않는다 — 앞서 묶인 파이프라인이나 백엔드 기본 파이프라인으로 대신 그리지 않는다(없는 이유는 셋업이 알렸다).
        if ( context._pCmd == nullptr || pso == nullptr )
            return;
        context.setPipeline( pso );
        if ( bindForDraw( context, pso, kInvalidDescriptorIndex, pMaterialTextureSRV, quarterTurns ) == false )
            return;
        // 패스 버퍼는 PSO · 공통 바인딩 뒤에 건다. setPipelineState 가 슬롯 상태를 비운다.
        if ( passBuffer != kInvalidDescriptorIndex )
            context._pCmd->bindStructuredBuffer( passBuffer, shaderslot::kPassBuffer );
        context._pCmd->draw( 3, 0 );
    }

    // 종류가 정하는 사실(비트 · 깃발 · 재사용 조건)은 `RenderPassTypeInfo` 표와 XML 에 두고, CPU 상태를 읽는 패스 몸통만 여기 코드로 둔다(언리얼 RDG · 유니티 SRP · Godot 도 패스 몸통은 코드다).
    // 실행 함수는 종류의 줄(XML)이 적은 원형 이름으로 등록부(`ViewPassExecutorRegistration`)에서 찾는다. 줄이 적은 원형이 없으면 오류로 멈춘다 — 그 패스를 조용히 건너뛰지 않는다.
    void FrameGraphExecutor::executePass( FramePassContext& context, const RenderGraphPassDesc& passDesc )
    {
        SW_PROFILE_SCOPE( "RT.Pass.execute" );
        // 타입은 로드 시점에 한 번 해석해 둔 값을 쓴다. 여기서 문자열을 다시 비교하면 디스패치와 PSO 생성이 서로 다른 표기를 받아 줄 여지가 생긴다.
        const hashed_string  passType        = passDesc._type;
        const string_view    passName        = passDesc._name.view();
        const hashed_string& depthAttachment = passDesc._depthAttachment;

        if ( context._pCmd == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.ExecutePassNoActiveIRHICommandList", "executePass: no active IRHICommandList" );
            return;
        }
        // 이번 뷰에서 꺼진 패스는 실행 계획에 없다(`selectGraphPlan`).

        // 이벤트 표지(캡처의 구간 이름) + GPU 브레드크럼 시작 · 끝 표지 — 디바이스 소실 때 끝난 패스와 돌던 패스를 이름으로 싣는다. 어느 길로 돌아가도 짝이 맞는다.
        const ScopedGPUPass passScope{ *context._pCmd, passName };
        context._passType  = passType;
        context._pPassDesc = &passDesc;
        {
            SW_PROFILE_SCOPE( "RT.Pass.registerResources" ); // 레지스트리를 비우고 프레임 공통 자원을 다시 등록하는 몫(패스마다)
            preparePassBindings( context );
            // 후처리 텍스처(LUT · 먼지 마스크)도 패스를 가리지 않는다 — 톤맵이 Tonemap 패스에도 후처리 체인(Present)에도 있고, 파이프라인 XML 이 자리를 정한다.
            registerPostProcessTextures( context );
            // 시간 누적 기록(첫 출력의 `_history`)을 읽는 칸 · 표본도 패스 종류를 보지 않는다. XML 에 시간 누적 패스를 더하면 코드 없이 받는다.
            bindOutputHistory( context, passDesc );
        }

        // 이 패스가 바인딩할 뎁스다. 파이프라인 XML 의 `_depthAttachment` 가 기준이고, 비어 있으면
        // 뎁스 없이 연다. "이 패스는 일부러 뎁스를 쓰지 않는다" 를 선언으로 표현할 수 있어야 한다. 뎁스 로드 연산은 여는 함수가 정한다(`claimLoad`).
        // 선언한 이름이 이번 프레임에 실제로 없으면(트랜지언트가 할당되지 않았으면) 뎁스 없이 진행한다.
        const hashed_string passDepth = ( depthAttachment.empty() == false && context._pView->_transientPool.findTexture( depthAttachment ) != nullptr )
                                          ? depthAttachment
                                          : hashed_string{};

        // 컬러 타깃은 파이프라인이 선언한 컬러 출력이다(로드 때 해석한 `_listResolvedColorOutput`, 선언 순서). 컬러를 그리는 패스(DrawsDeclaredColor)는
        // 로드가 선언을 요구하므로 비어 있지 않다. 이름(SceneColor · GBufferAlbedo · TAAColor 등)으로 짐작하지 않는다 — 다른 이름을 쓰는
        // 파이프라인에서 없는 첨부(핸들 0 — 무효)를 열었다.
        const vector<RenderGraphPassDesc::ResolvedAttachment>& listDeclaredColor = passDesc._listResolvedColorOutput;

        const RenderPassTypeInfo& info = RenderPassTypeInfo::find( passType );
        // 로드가 막았어야 할 상태다(검증 3-1). 여기서는 그리지 않고 끝낸다 — 백버퍼에 그리는 것보다 낫다.
        const bool bMissingDeclaredColor = info.usesDeclaredColor() && listDeclaredColor.empty();
        SW_ASSERT( bMissingDeclaredColor == false );
        if ( bMissingDeclaredColor )
            return;
        const ViewPassExecuteContext input{ *this, context, passType, passDesc, listDeclaredColor, passDepth, info.usesTransparentBatch() };
        const PassExecutor           executor = findPassExecutor( passType );
        // 뷰 패스 목록에는 뷰 패스 종류만 온다(로드 검증). 그 종류의 줄이 적은 원형 이름이 등록부에 없으면 그릴 함수가 없다 — 건너뛰지 않고 멈춘다.
        if ( executor == nullptr )
            FatalFormat::reportFatalError( "패스 '%#' 의 종류 '%#' 이 적은 실행 원형 '%#' 이 뷰 패스 원형 등록부에 없다(ViewPassExecutorRegistration) - 패스 종류 표의 _executor 철자를 본다", passName, passType, info.getExecutorName() );
        executor( input );
        clearUnclaimedAttachments( context );
        copyOutputHistories( context, passDesc );
    }

    void FrameGraphExecutor::preparePassBindings( FramePassContext& context )
    {
        context._resourceRegistry.reset();
        // 라이트는 패스 종류를 가리지 않는다. 포워드 지오메트리도, 디퍼드 풀스크린 조명도, 모듈 패스도 읽는다.
        // 그래서 인스턴스 버퍼(지오메트리 패스 전용)와 달리 여기서 모든 패스에 바인딩한다.
        registerLightBuffer( context );
        registerVirtualShadowPool( context );
        registerSurfaceDeformLayer( context );
        registerWaterRippleLayer( context );
        registerRainOcclusion( context );
    }

    SW_DEFINE_REGISTRY( ViewPassExecuteContext::getPassExecutorEntries, ViewPassExecutorRegistration::EntryList, RegistrationOrder::Insertion, TextCase::IgnoreCase )

    FrameGraphExecutor::PassExecutor FrameGraphExecutor::findPassExecutor( const hashed_string& type )
    {
        // 어느 종류가 어느 원형으로 도는지는 패스 종류 표의 줄이 이름으로 고른다(`RenderPassTypeInfo::getExecutorName`). 이름을 적지 않은 일반 풀스크린 종류는 표의 깃발(`GenericFullscreen`)이 고른다.
        const RenderPassTypeInfo& info = RenderPassTypeInfo::find( type );
        if ( info.isViewPass() == false )
            return nullptr;
        const hashed_string& executorName = info.getExecutorName();
        if ( executorName.empty() == false )
            return ViewPassExecutorRegistration::find( executorName );
        return info.isGenericFullscreen() ? ViewPassExecutorRegistration::find( ViewPassExecuteContext::kGenericFullscreenExecutor ) : nullptr;
    }

    bool FrameGraphExecutor::drawStrandHairDepth( FramePassContext& context, float32 shadowTexelNdc )
    {
        const RHIPipelineStateHandle pso       = _state._strandHairRenderer.findDepthPSO( _psoManager, *context._pPassDesc );
        const bool                   bNoTarget = _pDevice == nullptr || context._pCmd == nullptr;
        if ( bNoTarget || pso == nullptr )
            return false;
        const float32 drawWeight  = context._drawRoot._weight;
        context._drawRoot._weight = shadowTexelNdc; // strand_hair_depth.hlsl 은 이 칸으로 카메라(0)와 그림자 타일을 가른다
        context.setPipeline( pso );
        const bool bBound = bindForDraw( context, pso, kInvalidDescriptorIndex );
        if ( bBound )
            _state._strandHairRenderer.draw( *context._pCmd );
        context._drawRoot._weight = drawWeight;
        return bBound;
    }

    void FrameGraphExecutor::copyOutputHistories( FramePassContext& context, const RenderGraphPassDesc& passDesc )
    {
        // 기록 첨부(`_history`)를 쓴 패스는 끝에 출력을 기록으로 복사한다 — 패스 종류를 보지 않는다(다음 프레임의 이 패스 · 읽는 패스가 지난 내용으로 읽는다).
        // 기록 텍스처는 셋업이 만들었고(`FrameViewResources::updateOutputHistory`), 이 패스가 복사 대상으로 선언했다(`appendEngineResourceAccesses`). 꺼져 원본을 가리키는 출력은 복사하지 않는다.
        const FrameViewTarget& view = *context._pView;
        for ( const RenderGraphPassDesc::ResolvedAttachment& output : passDesc._listResolvedColorOutput )
        {
            if ( output._historyResource.empty() || view._transientPool.isForwarded( output._attachment ) )
                continue;
            const FrameViewHistory*                 pHistory = view.findAttachmentHistory( output._attachment );
            const RenderGraphTextureCopyDestination historyResource{ output._historyResource };
            const RHITextureHandle                  texture    = view._transientPool.findTexture( output._attachment );
            const bool                              bNoTexture = pHistory == nullptr || texture == nullptr;
            if ( bNoTexture || context._pGraphPass->isRegistered( historyResource ) == false )
                continue;
            context._pCmd->blitTexture( texture, pHistory->getCurrent()._texture );
            context._pGraphPass->transition( historyResource, RenderGraphAccess::ShaderRead ); // 복사는 기록을 렌더 타깃 상태로 남긴다 — 다음 프레임이 그대로 샘플하지 않게
        }
    }

    void FrameGraphExecutor::bindOutputHistory( FramePassContext& context, const RenderGraphPassDesc& passDesc )
    {
        // 꺼져 원본을 가리키는 출력은 그리지 않으므로 기록도 걸지 않는다(`copyOutputHistories` 와 같은 규칙).
        if ( passDesc._listResolvedColorOutput.empty() )
            return;
        const FrameViewTarget&                         view   = *context._pView;
        const RenderGraphPassDesc::ResolvedAttachment& output = passDesc._listResolvedColorOutput[0];
        if ( output._historyResource.empty() || view._transientPool.isForwarded( output._attachment ) )
            return;
        const FrameViewHistory* pHistory = view.findAttachmentHistory( output._attachment );
        if ( pHistory == nullptr )
            return;
        // 표본 번호는 렌더러 하나의 지터 위상이다(`FrameRenderState::_temporalJitter`). 늦게 생긴 뷰도 주 시점과 같은 표본을 쓰고, 사진 앞 정착이 기다리는 바퀴 처음과 맞는다.
        const TransientAttachmentPool::Attachment& target  = view._transientPool.find( output._attachment );
        const float3                               sample  = TemporalJitterSequence::computeHistorySample( _state._temporalJitter.getSampleIndex( view.computeTemporalJitterPhaseCount() ) );
        const float32                              divisor = target._width > 0 ? static_cast<float32>( view._transientPool.getWidth() ) / static_cast<float32>( target._width ) : 1.0f;
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::TemporalSample ), float4{ sample._x, sample._y, sample._z, divisor } );

        const EngineTextureRole historyRole = passDesc._resolvedHistoryRole;
        if ( historyRole == EngineTextureRole::Invalid )
            return;
        const FrameViewHistory& history = *pHistory;
        if ( history.isReadable() == false )
        {
            // 기록을 버리는 프레임(처음 · 컷 · 쉬던 패스를 다시 켠 첫 프레임)과 텍스처가 없는 기록은 이번 원본을 기록 칸에 건다. 섞어도 이번 그림만 남는다.
            // 원본을 기록 텍스처에 복사하지 않는 것은 형식이 다를 수 있어서다(원본 R8G8B8A8, 기록 R16G16B16A16. D3D 의 복사는 같은 형식만 받는다). 패스 끝 복사가 기록을 새로 채운다.
            const RenderGraphPassDesc::ResolvedAttachment* pSource = passDesc.findInputByRole( EngineTextureRole::SourceColor );
            if ( pSource != nullptr )
                registerPassTexture( context, resolveInputRole( historyRole ), pSource->_attachment );
            return;
        }
        // 기록은 이 패스가 복사 대상으로 선언한 뷰 자원이다. 읽기 앞에 셰이더 읽기로 옮긴다(지난 프레임이 그 상태로 남겼고 새로 만든 텍스처만 실제로 옮겨진다).
        const RenderGraphTextureCopyDestination historyResource{ output._historyResource };
        if ( context._pGraphPass->isRegistered( historyResource ) == false )
            return;
        context._pGraphPass->transition( historyResource, RenderGraphAccess::ShaderRead );
        context._resourceRegistry.registerTexture( resolveInputRole( historyRole ), history.getPrevious()._texture, history.getPrevious()._srv );
    }

    const FrameViewHistory* FrameGraphExecutor::findPassHistory( const FrameViewTarget& view, const RenderGraphPassDesc& passDesc ) const
    {
        // 시간 누적 패스(TAA · 볼륨 구름)가 읽는 자기 기록 — 첫 컬러 출력의 기록이다(로드 검증이 그 출력에 `_history` 를 요구한다).
        return passDesc._listResolvedColorOutput.empty() ? nullptr : view.findAttachmentHistory( passDesc._listResolvedColorOutput[0]._attachment );
    }

    const FrameViewHistory* FrameGraphExecutor::findReadablePassHistory( const FramePassContext& context, const RenderGraphPassDesc& passDesc ) const
    {
        const FrameViewHistory* pHistory = findPassHistory( *context._pView, passDesc );
        if ( pHistory == nullptr || pHistory->isReadable() == false )
            return nullptr;
        const RenderGraphTextureCopyDestination historyResource{ passDesc._listResolvedColorOutput[0]._historyResource };
        return context._pGraphPass->isRegistered( historyResource ) ? pHistory : nullptr;
    }

    bool FrameGraphExecutor::declarePassHistoryWeight( const FramePassContext& context, const RenderGraphPassDesc& passDesc, float32 historyWeight )
    {
        // 기록 칸마다 쓰는 패스는 하나라 병렬 기록에서도 같은 칸을 둘이 쓰지 않는다. 정착 표본은 기록이 끝난 뒤 읽는다(`FrameRenderer::getConvergenceSample`).
        if ( passDesc._listResolvedColorOutput.empty() == false )
        {
            for ( FrameAttachmentHistory& attachmentHistory : context._pView->_listAttachmentHistory )
            {
                if ( attachmentHistory._attachment != passDesc._listResolvedColorOutput[0]._attachment )
                    continue;
                // 고정 비율로 섞는 패스인데 첨부가 다른 방식을 고르면 정착이 이 기록을 엉뚱한 조건으로 기다린다
                if ( attachmentHistory._blend != RenderHistoryBlend::FixedWeight )
                {
                    SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.HistoryBlendNotFixedWeight", "Pass '%#' blends its history by a fixed weight - declare _history=\"FixedWeight\" on attachment '%#'", passDesc._name,
                                          attachmentHistory._attachment.c_str() );
                }
                attachmentHistory._historyWeight = historyWeight;
            }
        }
        return findReadablePassHistory( context, passDesc ) != nullptr;
    }

    RHIRenderPassLoadOp FrameGraphExecutor::claimLoad( const FramePassContext& context, const hashed_string& name )
    {
        // 첫 쓰기 패스가 같은 첨부를 두 번 여는 일이 있다(사본을 뜨고 다시 여는 후처리 머티리얼) — 패스 안의 둘째부터는 풀의 기록이 Load 로 돌린다.
        const bool bFirstWriter = context._pGraphPass != nullptr && context._pGraphPass->isFirstWriter( name );
        if ( bFirstWriter == false || context._pView->_transientPool.markCleared( name ) == false )
            return RHIRenderPassLoadOp::Load;
        return context._pView->_transientPool.find( name )._ops._loadOp;
    }

    void FrameGraphExecutor::clearUnclaimedAttachments( FramePassContext& context )
    {
        const TransientAttachmentPool& pool = context._pView->_transientPool;
        for ( const RenderGraphResourceAccess& access : *context._pGraphPass->_pListAccess )
        {
            const bool bDepth      = access._access == RenderGraphAccess::DepthWrite;
            const bool bAttachment = bDepth || access._access == RenderGraphAccess::RenderTarget;
            // 원본을 가리키는 이름(꺼진 효과의 출력)은 지울 자기 내용이 없다. 풀에 없는 이름(스왑체인 · 엔진 자원)은 주인이 첫 내용을 정한다.
            const TransientAttachmentPool::Attachment* const pOwn      = bAttachment && access._bFirstWrite != 0 ? pool.findOwn( access._resource ) : nullptr;
            const bool                                       bNothing  = pOwn == nullptr || pOwn->_texture == nullptr;
            const bool                                       bNotOwned = bNothing || pool.isForwarded( access._resource );
            if ( bNotOwned || claimLoad( context, access._resource ) != RHIRenderPassLoadOp::Clear )
                continue;
            const RHIAttachmentOps&                   ops = pOwn->_ops;
            const RHIRenderPassBeginInfo::ColorTarget color{ pOwn->_texture, RHIRenderPassLoadOp::Clear, ops._storeOp, ops._clearColor };
            context.beginRenderPass( bDepth ? RHIRenderPassBeginInfo::depthOnly( pOwn->_texture, RHIRenderPassLoadOp::Clear, ops._storeOp, ops._clearDepth, ops._clearStencil )
                                            : RHIRenderPassBeginInfo::colors( &color, 1 ) );
            context._pCmd->endRenderPass();
        }
    }

    void FrameGraphExecutor::executeFullscreenInto( FramePassContext& context, RHIPipelineStateHandle pso, const hashed_string& targetName, const RHITextureSRVIndex* pNamedTextureSRV )
    {
        if ( beginColorPass( context, targetName, hashed_string{} ) == false )
            return;
        drawFullscreen( context, pso, 0, pNamedTextureSRV );
        context.endRenderPass();
    }

    void FrameGraphExecutor::executeFullscreenOverOutput( const ViewPassExecuteContext& input, RHIPipelineStateHandle pso, RHIBufferSRVIndex passBuffer )
    {
        if ( pso == nullptr )
            return;
        FramePassContext&    context = input._context;
        const hashed_string& target  = input._listDeclaredColor[0]._attachment;
        registerDeclaredInputs( context, input._passDesc );
        if ( beginColorPass( context, target, hashed_string{} ) == false )
            return;
        drawFullscreen( context, pso, 0, nullptr, passBuffer );
        context.endRenderPass();
    }

    bool FrameGraphExecutor::prepareGenericFullscreenPass( const ViewPassExecuteContext& input )
    {
        FramePassContext&          context  = input._context;
        const RenderGraphPassDesc& passDesc = input._passDesc;
        // 이 뷰에서 빠진 패스는 셋업이 출력 이름을 원본에 잇거나 비웠다(`applyViewPassSelection` — 꺼진 효과, 읽는 패스가 모두 빠진 패스). 아무것도 기록하지 않는다.
        // 후처리를 끈 뷰 · 품질로 꺼지는 효과(`shouldSkipWithoutPostProcess`)도 모두 이 길이다 — 원본을 복사하거나 셰이더가 원본을 고르던 길은 지웠다.
        if ( context._pView->_transientPool.isForwarded( input._listDeclaredColor[0]._attachment ) )
            return false;
        // 컴퓨트 구현(`_implementation="Compute"`)은 네이티브 bindless 에서만 돈다. 에뮬 백엔드는 픽셀 구현이다 — 능력이 정한 길이고 PSO 도 그 백엔드에는 만들지 않는다.
        if ( passDesc.usesComputeImplementation( _pDevice->supportsNativeBindlessSampling() ) )
        {
            executeComputeImplementation( input );
            return false;
        }
        registerDeclaredInputs( context, passDesc );
        _autoExposure.recordAutoExposure( context, *context._pView, passDesc );
        return true;
    }

    bool FrameGraphExecutor::hasPostProcessMaterialDraw( const FrameViewTarget& view, PostProcessBlendableLocation location )
    {
        return view._settings.usesPostProcess() && ContainerUtil::containsIf( view._postProcess._listMaterialPass, [location]( const FrameViewTarget::PostProcessMaterialPass& draw )
        { return draw._location == location && draw._pso != nullptr; } );
    }

    bool FrameGraphExecutor::canDrawTonemapToOutput( const FrameViewTarget& view ) const
    {
        const RenderGraphPassDesc* const pTonemap = _pipelineResource.findUniquePass( "Tonemap" );
        const RenderGraphPassDesc* const pPresent = _pipelineResource.findUniquePass( "Present" );
        const bool                       bNoPass  = pTonemap == nullptr || pPresent == nullptr;
        if ( bNoPass || pTonemap->_listResolvedColorOutput.empty() )
            return false;
        if ( isPassEnabledInView( view, pTonemap ) == false )
            return false;
        const RenderGraphPassDesc::ResolvedAttachment& output  = pTonemap->_listResolvedColorOutput[0];
        const RenderGraphPassDesc::ResolvedAttachment* pSource = pPresent->findInputByRole( EngineTextureRole::SourceColor );
        const TransientAttachmentPool&                 pool    = view._transientPool;
        // Present 가 읽는 것이 톤맵 출력 그대로여야 한다(사이의 덧그리기 패스가 없어 이름이 이어졌다).
        const bool bNoOutput = pSource == nullptr || pool.isForwarded( output._attachment );
        if ( bNoOutput || pool.resolveName( pSource->_attachment ) != output._attachment )
            return false;
        const bool bDrawsOverTonemap = hasPostProcessMaterialDraw( view, PostProcessBlendableLocation::ReplacingTonemap );
        const bool bUpscale          = view._postProcess._bUpscaleThisFrame == SW_TRUE;
        const bool bCompute          = pTonemap->usesComputeImplementation( _pDevice->supportsNativeBindlessSampling() );
        // `gpu.inspect` 의 화면 색 출력은 Present 셰이더(present_output.hlsli)에만 있다 — 톤맵이 화면에 바로 그리면 그 줄이 사라진다.
        const bool bNeedsPresent = bDrawsOverTonemap || bUpscale || _state._gpuMessages.isActive();
        // 선택 스테이지가 있는 톤맵은 화면을 다 덮는다는 보장도 화면 회전(루트 상수)도 없다.
        const bool bCustomShape = bCompute || pTonemap->hasOptionalStage();
        const bool bNeedsSource = bCustomShape || output._historyResource.empty() == false;
        if ( bNeedsPresent || bNeedsSource )
            return false;
        // 그래프 밖에서 첨부를 읽는 쪽(캡처 · NaN 검사)은 첨부를 써야 하고, gpu.show 는 Present 의 원본을 바꾼다.
        const bool bReadOutsideGraph = isPassCaptured( view, *pTonemap ) || isAttachmentExtracted( view, output._attachment );
        if ( bReadOutsideGraph || findVisualizedTarget( view ) != nullptr )
            return false;
        // 톤맵 출력을 따로 읽거나 그 위에 그리는 패스(파생 파이프라인 · 모듈 확장)가 있으면 첨부가 있어야 한다.
        for ( const RenderGraphPassDesc& pass : _pipelineResource.getDesc()._listPass )
        {
            const bool bSkip = &pass == pPresent || &pass == pTonemap || isPassEnabledInView( view, &pass ) == false ||
                               ( pass._listResolvedColorOutput.empty() == false && pool.isForwarded( pass._listResolvedColorOutput[0]._attachment ) );
            if ( bSkip )
                continue;
            for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
            {
                if ( pool.resolveName( input._attachment ) == output._attachment )
                    return false;
            }
            if ( pass._blendableLocation == PostProcessBlendableLocation::ReplacingTonemap )
                continue; // 그 자리는 늘 톤맵 출력을 선언한다 — 그릴 것이 있는지는 위에서 봤다
            for ( const RenderGraphPassDesc::ResolvedAttachment& written : pass._listResolvedColorOutput )
            {
                if ( written._attachment == output._attachment )
                    return false;
            }
        }
        const auto isTonemapIndex = [&output, pSource]( const optional<uint32> index )
        { return index.has_value() && ( index == output._declaredIndex || index == pSource->_declaredIndex ); };
        for ( const ExtensionFramePass& modulePass : _extensionHost.getPasses() )
        {
            const ExtensionPassAttachmentIndex& index = *modulePass._pAttachmentIndex;
            if ( ContainerUtil::containsIf( index._listRead, isTonemapIndex ) || ContainerUtil::containsIf( index._listWrite, isTonemapIndex ) )
                return false;
        }

        // 첨부와 대상이 같은 크기여야 그림이 같다(화면 사각형 · 정수 업스케일 · 배율은 Present 가 맞춘다).
        const PresentTarget                        target          = resolvePresentTarget( view, true );
        const bool                                 bWholeOutput    = target._bOwnOutput == SW_TRUE || ( view._settings.isFullRect() && view._settings._upscaleZoom == 0 );
        const TransientAttachmentPool::Attachment& attachment      = pool.find( output._attachment );
        const bool                                 bNotOutputSized = attachment._width != target._width || attachment._height != target._height;
        const bool                                 bNoTexture      = attachment._texture == nullptr;
        const bool                                 bUnusable       = bNoTexture || bNotOutputSized;
        if ( bWholeOutput == false || bUnusable )
            return false;
        const bool bViewSized = attachment._bViewSized != 0;
        return view.scaleToRect( attachment._width, bViewSized, attachment._space, true ) == attachment._width &&
               view.scaleToRect( attachment._height, bViewSized, attachment._space, false ) == attachment._height;
    }

    bool FrameGraphExecutor::isTiledLightingReady( const FrameViewTarget& view ) const
    {
        bool bReady = view._deferredTileCapacity > 0 && _psoManager.getEnginePSO( "DeferredTileClassify" ) != nullptr;
        for ( uint32 tileClass = 0; tileClass < kDeferredTileClassCount; ++tileClass )
        {
            bReady = bReady && _state._deferredTilePSOs.find( _psoManager, tileClass ) != nullptr;
        }
        return bReady;
    }

    void FrameGraphExecutor::executeComputeImplementation( const ViewPassExecuteContext& input )
    {
        // 셰이더의 SwRootConstants(post_bloom.hlsl · depth_of_field.hlsl 의 SW_PASS_COMPUTE 절)와 같은 배치이고 `shaderslot::kRootConstantDwords` 안이다.
        struct RootConstants
        {
            uint32  _outputIndex{ 0 };                       ///< 출력 RW 번호
            uint32  _sourceIndex{ kInvalidDescriptorIndex }; ///< SourceColor 의 bindless 번호
            uint32  _depthIndex{ kInvalidDescriptorIndex };  ///< SceneDepth 의 bindless 번호(읽지 않는 패스는 kInvalidIndex)
            uint32  _width{ 0 };                             ///< 출력 크기
            uint32  _height{ 0 };
            float32 _arrSourceTexel[2]{ 0.0f, 0.0f };                    ///< 원본 텍셀 크기(1 / 원본 크기)
            float32 _arrParam[3]{ 0.0f, 0.0f, 0.0f };                    ///< 블룸 g_BloomParams.xyz · 피사계 심도 g_CameraLens.xyz
            float32 _arrInvViewProjColumn3[4]{ 0.0f, 0.0f, 0.0f, 0.0f }; ///< g_InvViewProj 의 4 열(뷰 깊이 복원 — 동차 w 만 쓴다)
        };
        static_assert( sizeof( RootConstants ) / sizeof( uint32 ) <= shaderslot::kRootConstantDwords, "compute implementation root constants exceed the root block" );

        FramePassContext&                          context  = input._context;
        const RenderGraphPassDesc&                 passDesc = input._passDesc;
        const hashed_string&                       target   = input._listDeclaredColor[0]._attachment;
        ComputePipeline                            pipeline;
        const TransientAttachmentPool::Attachment* pOutput = nullptr;
        if ( tryGetComputeOutput( input, pipeline, pOutput ) == false )
            return;
        const TransientAttachmentPool::Attachment& output = *pOutput;
        // 입력은 레벨 콜백이 셰이더 읽기로, 출력은 이 패스의 UAV 선언으로 RW 텍스처 상태로 옮겼다(`registerPassCallbacks`). 칸은 PSO 뒤에 건다.
        IRHIPassCommandList& cmd = *context._pCmd;
        cmd.setComputePipelineState( pipeline._pso );
        // 크기는 뷰 사각형이 덮는 텍셀이다(자동 렌더 배율 — 풀은 그대로). 원본 텍셀도 사각형 기준이라 셰이더의 픽셀 → UV · 클램프가 사각형 안에 머문다.
        RootConstants constants{};
        constants._outputIndex = cmd.bindComputeRWTexture( ComputePassShader::kOutputSlot, output._uav );
        constants._width       = context._pView->scaleToRect( output, true );
        constants._height      = context._pView->scaleToRect( output, false );
        // 입력은 역할로 고른다(로드가 계약을 검사했다). 원본 · 깊이는 SRV 로 읽는다 — 깊이 형식은 RW 로 묶을 수 없다.
        for ( const RenderGraphPassDesc::ResolvedAttachment& resolved : passDesc._listResolvedInput )
        {
            const TransientAttachmentPool::Attachment& source = context._pView->_transientPool.find( resolved._attachment );
            const EngineTextureRole                    role   = resolved._role;
            if ( source._srv == kInvalidDescriptorIndex )
                continue;
            if ( role == EngineTextureRole::SourceColor )
            {
                constants._sourceIndex       = cmd.bindComputeTextureParameter( EngineTextureRole::SourceColor, source._srv );
                constants._arrSourceTexel[0] = 1.0f / static_cast<float32>( MathUtil::max( context._pView->scaleToRect( source, true ), 1u ) );
                constants._arrSourceTexel[1] = 1.0f / static_cast<float32>( MathUtil::max( context._pView->scaleToRect( source, false ), 1u ) );
            }
            else if ( role == EngineTextureRole::SceneDepth )
            {
                constants._depthIndex = cmd.bindComputeTextureParameter( EngineTextureRole::SceneDepth, source._srv );
            }
        }
        // 엔진 상수(시드가 이미 채운 값)에서 효과의 값을 옮긴다 — 컴퓨트 PSO 에는 PassCB 가 묶이지 않는다. 어느 상수인지는 종류의 줄이 적는다(표 검사가 컴퓨트 구현 줄에 요구한다).
        uint32                         valueSize     = 0;
        const optional<EngineConstant> paramConstant = RenderPassTypeInfo::find( input._passType ).getComputeImplementationConstant();
        SW_ASSERT( paramConstant.has_value() );
        const uint8* pParam = paramConstant.has_value() ? context._passValues.find( EngineConstantNames::getBuiltin().get( *paramConstant ), valueSize ) : nullptr;
        if ( pParam != nullptr && valueSize >= sizeof( constants._arrParam ) )
            Memory::copy( constants._arrParam, pParam, sizeof( constants._arrParam ) );
        const uint8* pInvViewProj = context._passValues.find( EngineConstantNames::getBuiltin().get( EngineConstant::InvViewProj ), valueSize );
        if ( pInvViewProj != nullptr && valueSize == sizeof( float4x4 ) )
        {
            // 셰이더는 mul( 행벡터, M ) 이다 — 동차 w 는 M 의 4 열(_14, _24, _34, _44)과의 내적이다(C++ float4x4 는 행 우선 _ij 그대로 올라간다).
            float4x4 invViewProj{};
            Memory::copy( &invViewProj, pInvViewProj, sizeof( float4x4 ) );
            constants._arrInvViewProjColumn3[0] = invViewProj._14;
            constants._arrInvViewProjColumn3[1] = invViewProj._24;
            constants._arrInvViewProjColumn3[2] = invViewProj._34;
            constants._arrInvViewProjColumn3[3] = invViewProj._44;
        }
        if ( constants._sourceIndex == kInvalidDescriptorIndex )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.ComputeImplementationNoSource", "Pass '%#' compute implementation has no SourceColor view - it does not run", passDesc._name );
            return;
        }
        cmd.setComputeRootConstants( sizeof( constants ) / sizeof( uint32 ), &constants, 0 );
        cmd.dispatchThreads( constants._width, constants._height, 1 );
        (void)claimLoad( context, target );
    }

    bool FrameGraphExecutor::tryGetComputeOutput( const ViewPassExecuteContext& input, ComputePipeline& outPipeline, const TransientAttachmentPool::Attachment*& pOutOutput )
    {
        outPipeline = _psoManager.findPipelineComputePSO( input._passDesc._name );
        pOutOutput  = &input._context._pView->_transientPool.find( input._listDeclaredColor[0]._attachment );
        if ( outPipeline.isValid() && pOutOutput->_uav != kInvalidDescriptorIndex )
            return true;
        SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.ComputePassNotReady", "Compute pass '%#' has no PSO or no RW output - it does not run", input._passDesc._name );
        return false;
    }

    RHITextureSRVIndex FrameGraphExecutor::transitionOutputHistoryForRead( const FramePassContext& context, const RenderGraphPassDesc& passDesc ) const
    {
        // 출력의 지난 프레임 기록 — 이 패스가 복사 대상으로 쥔다(끝의 `copyOutputHistories`).
        const FrameViewHistory* pHistory = findReadablePassHistory( context, passDesc );
        if ( pHistory == nullptr )
            return RHITextureSRVIndex{};
        context._pGraphPass->transition( RenderGraphTextureCopyDestination{ passDesc._listResolvedColorOutput[0]._historyResource }, RenderGraphAccess::ShaderRead );
        return pHistory->getPrevious()._srv;
    }

    bool FrameGraphExecutor::beginDeclaredColorPass( const ViewPassExecuteContext& input )
    {
        const vector<RenderGraphPassDesc::ResolvedAttachment>& listDeclaredColor = input._listDeclaredColor;
        const uint32                                           colorCount        = MathUtil::min( static_cast<uint32>( listDeclaredColor.size() ), static_cast<uint32>( kMaxColorAttachments ) );
        hashed_string                                          arrName[kMaxColorAttachments]{};
        for ( uint32 colorIndex = 0; colorIndex < colorCount; ++colorIndex )
        {
            arrName[colorIndex] = listDeclaredColor[colorIndex]._attachment;
        }
        return beginColorPassMrt( input._context, arrName, colorCount, input._passDepth );
    }

    bool FrameGraphExecutor::copyAttachment( FramePassContext& context, const hashed_string& source, const hashed_string& destination )
    {
        const RHITextureHandle sourceTexture      = context._pView->_transientPool.findTexture( source );
        const RHITextureHandle destinationTexture = context._pView->_transientPool.findTexture( destination );
        if ( sourceTexture == nullptr || destinationTexture == nullptr )
            return false;
        context._pCmd->blitTexture( sourceTexture, destinationTexture );
        (void)claimLoad( context, destination ); // 복사가 칠했으니 이 패스의 렌더 패스가 지우면 안 된다
        return true;
    }

    bool FrameGraphExecutor::isPassDisabledInView( const FrameViewTarget& view, uint32 passIndex ) const
    {
        // 파이프라인 패스 목록 밖(모듈 확장 패스)은 고르기가 보지 않는다 — 고르기 결과 밖이면 돈다.
        const vector<uint8>& listPassDisabled = view._listPassDisabled;
        return passIndex < listPassDisabled.size() && listPassDisabled[passIndex] == SW_TRUE;
    }

    bool FrameGraphExecutor::isPassEnabledInView( const FrameViewTarget& view, const RenderGraphPassDesc* pPass ) const
    {
        if ( pPass == nullptr )
            return false;
        const uint32 passIndex = static_cast<uint32>( pPass - _pipelineResource.getDesc()._listPass.data() );
        return isPassDisabledInView( view, passIndex ) == false;
    }

    void FrameGraphExecutor::drawCanvasTo( FramePassContext& context, const PresentTarget& to, const CanvasDrawList& list, uint32 quadBase, uint32 colorVisionMode )
    {
        // 미리 돌린 백버퍼면 렌더 영역은 실제 이미지 크기이고 캔버스가 클립 위치 · 가위를 돌린다(canvas.hlsl · `CanvasRenderer::drawList`). 대상 전체가 뷰포트다.
        const RHIPipelineStateHandle pso      = _psoManager.findOutputPSO( "Canvas", to._format ); // 셋업에 없으면 멈춘다(다른 포맷의 PSO 로 대신하지 않는다)
        const RHISurfaceRotation     rotation = to.getRotation();
        context.beginRenderPass( RHIRenderPassBeginInfo::color( to._texture, RHIRenderPassLoadOp::Load ).setExtent( rotation.getPhysicalExtent() ) );
        (void)_state._canvasRenderer.drawList( *context._pCmd, list, quadBase, pso, rotation, colorVisionMode );
        context.endRenderPass();
    }

    void FrameGraphExecutor::copyCaptureAndDrawDevOverlay( FramePassContext& context, const RenderGraphPassDesc& passDesc, const PresentTarget& target )
    {
        // 스왑체인의 마지막 쓰기 패스만 캡처를 화면에 낸다 — 미리 돌린 화면은 그리기가 이미 화면에 했고(`shouldDrawCaptureOnScreen`), 아니면 캡처를 화면으로 복사한다.
        const bool bLastWriter = isLastSwapchainWriter( passDesc );
        const bool bCopyToBack = target._bCaptureToBack == SW_TRUE && bLastWriter;
        if ( bCopyToBack && shouldDrawCaptureOnScreen( target ) == false )
            context._pCmd->blitTexture( target._texture, _displayEncode.getScreenTarget() );
        if ( target._bCaptureFromOutput == SW_TRUE && bLastWriter )
            _pCapture->copyPresentCaptureFromOutput( *context._pCmd, target._texture, target._width, target._height, target._format );
        drawDevOverlay( context, passDesc, target ); // 사진 캡처가 끝난 뒤 화면에만 그린다
    }

    void FrameGraphExecutor::drawDevOverlay( FramePassContext& context, const RenderGraphPassDesc& passDesc, const PresentTarget& target )
    {
        // 순서가 계약이다: 사진 캡처(캡처 텍스처에 그리기 · 출력에서 복사)가 끝난 뒤, 화면에 나가는 대상에만 그린다 — 사진 · 골든에 개발 겹치기가 들지 않는다.
        // 백버퍼 사진(`_bScreenshotFromBackBuffer`)은 겹치기까지 그린 뒤의 스왑체인 이미지를 떠 순서로는 뺄 수 없다 — 켠 동안에는 그리지 않는다
        // (창이 보이는 실행의 Scenario HUD 는 단계 · 프레임 글이 장마다 달라, 들면 회전 시나리오의 같은 그림 판정이 진다).
        if ( _state._settings._bScreenshotFromBackBuffer != SW_FALSE )
            return;
        const CanvasDrawList& list = _state._canvasRenderer.getFrame().getDevOverlay();
        // 화면 대상은 장치에 묻는다(`getTargetTransform` · `getUITargetFormat`). 겹칠 것이 없는 프레임(배포 · 대부분)은 묻지 않도록 값싼 조건을 먼저 본다.
        const bool bCanOverlay = list.isEmpty() == false && isLastSwapchainWriter( passDesc ) && context._pView == _pMainOutputCanvasView && target._bOwnOutput == SW_FALSE &&
                                 target._width > 0 && target._height > 0;
        if ( bCanOverlay == false )
            return;
        const bool             bOnScreen    = target._bCapture == SW_FALSE || target._bCaptureToBack == SW_TRUE; // 크기를 덮어쓴 캡처는 화면에 나가지 않는다
        const PresentTarget    screenTarget = resolveScreenTarget( target );                                     // `kRHIBackBufferTexture` = 스왑체인(미리 돌린 화면도 같다), HDR 출력이면 UI RT
        const RHITextureHandle screen       = screenTarget._texture;
        const RHITextureHandle sceneTarget  = _displayEncode.getSceneTarget();
        // 호스트 타깃(에디터 게임 뷰)에는 그리지 않는다. HDR 출력의 Present 는 장면 출력 RT 에 그렸어도 화면에 나가는 대상이다(겹치기는 UI RT 에 그린다).
        const bool bBackBuffer = target._bCaptureToBack == SW_TRUE || target._texture == screen || ( sceneTarget != nullptr && target._texture == sceneTarget );
        if ( bOnScreen == false || bBackBuffer == false )
            return;
        // 화면 — 캡처를 낸 뒤이거나 처음부터 화면에 그린 프레임이다. 화면 대상(스왑체인 · HDR UI RT)은 모두 UI 대상 포맷이라 셋업이 그 포맷의 캔버스 PSO 를 만든다.
        drawCanvasTo( context, screenTarget, list, _state._canvasRenderer.getDevOverlayQuadBase(), 0u );
    }

    void FrameGraphExecutor::executeExtensionPass( FramePassContext& context, const ExtensionFramePass& pass )
    {
        if ( context._pCmd == nullptr )
            return;
        const ScopedGPUPass passScope{ *context._pCmd, pass._graphName.view() };
        context._passType  = hashed_string{};
        context._pPassDesc = nullptr;
        preparePassBindings( context );
        ExtensionPassContext moduleContext( *this, context, pass );
        ( *pass._pExecute )( moduleContext );
        clearUnclaimedAttachments( context );
    }

    bool FrameGraphExecutor::canDrawExtensionPass( const FramePassContext& context, const ExtensionFramePass& pass, vector_reference<const ExtensionConstant> listConstant )
    {
        if ( pass._pso == nullptr || context._pCmd == nullptr )
        {
            FrameExtensionPasses::logFailureOnce( "nodraw", pass._graphName.view(), "pass has no program - nothing is drawn" );
            return false;
        }
        if ( listConstant.size() > kExtensionMaxConstantCount )
        {
            FrameExtensionPasses::logFailureOnce( "constants", pass._graphName.view(), "pass has too many constants - nothing is drawn" );
            return false;
        }
        return true;
    }

    bool FrameGraphExecutor::beginExtensionPass( FramePassContext& context, const ExtensionFramePass& pass )
    {
        for ( const ExtensionPassParams::Read& read : pass._pParams->_listRead )
        {
            registerPassTexture( context, resolveInputRole( read._role ), read._attachment );
        }
        return beginColorPass( context, pass._colorTarget, pass._depthTarget );
    }

    bool FrameGraphExecutor::drawModuleFullscreen( FramePassContext& context, const ExtensionFramePass& pass, vector_reference<const ExtensionConstant> listConstant )
    {
        if ( canDrawExtensionPass( context, pass, listConstant ) == false )
            return false;
        const ScopedExtensionConstant constantScope( context, _frameArena, listConstant );
        if ( beginExtensionPass( context, pass ) == false )
            return false;
        drawFullscreen( context, pass._pso );
        context.endRenderPass();
        return true;
    }

    bool FrameGraphExecutor::drawExtensionElements( FramePassContext& context, const ExtensionFramePass& pass, vector_reference<const ExtensionConstant> listConstant )
    {
        if ( canDrawExtensionPass( context, pass, listConstant ) == false )
            return false;
        if ( _extensionHost.getDrawElements().empty() )
            return true; // 그릴 것이 없으면 렌더 패스를 열지 않는다(첫 쓰기면 패스 끝의 `clearUnclaimedAttachments` 가 지운다)
        const ScopedExtensionConstant constantScope( context, _frameArena, listConstant );
        if ( beginExtensionPass( context, pass ) == false )
            return false;
        bool bAllDrawn{ true };
        for ( const ExtensionDrawElement& element : _extensionHost.getDrawElements() )
        {
            // 메시 표는 셋업(`FrameExtensionPasses::collectFrame`)이 채웠다 — 기록 중에는 읽기만 한다. 없으면 셋업이 이유를 남겼다.
            const Mesh* pMesh = _extensionHost.findMesh( element._mesh );
            if ( pMesh == nullptr || pMesh->getRenderData().isRHIValid() == false )
            {
                bAllDrawn = false;
                continue;
            }
            const Mesh&  mesh       = *pMesh;
            const uint32 indexCount = mesh.getIndexCount(); // LOD 0 전체
            if ( indexCount == 0 )
                continue;
            // 월드 행렬과 요소 상수는 루트 상수다(extension_draw_demo.hlsl g_SwDrawMatrix · g_SwDrawConstants). PassCB 바이트가 그대로라 요소마다 PassCB 칸을 잡지 않는다.
            static_assert( sizeof( FramePassContext::DrawRootConstants::_arrConstant ) == sizeof( ExtensionDrawElement::_arrConstant ), "요소 상수 칸 수가 루트 블록(g_SwDrawConstants)과 다르다" );
            context._drawRoot._matrix = element._world;
            for ( uint32 constantIndex = 0; constantIndex < ExtensionDrawElement::kConstantCount; ++constantIndex )
            {
                context._drawRoot._arrConstant[constantIndex] = element._arrConstant[constantIndex];
            }
            context.setPipeline( pass._pso ); // 정점 슬롯을 비운다 — 메시 스트림은 그 뒤에 건다
            RHIMeshVertexStreams::bind( *context._pCmd, mesh.getRenderData().getVertexBuffer(), mesh.getAttributeStreamOffset(), mesh.getVertexFormat() );
            context._pCmd->setIndexBuffer( mesh.getRenderData().getIndexBuffer(), mesh.getRenderData().getIndexStride(), 0 );
            if ( bindForDraw( context, pass._pso, kInvalidDescriptorIndex ) )
            {
                context._pCmd->drawIndexedInstanced( indexCount, element._instanceCount, 0, 0, 0 );
                SW_PROFILE_COUNT( "RT.Draw.extensionDraws", 1 ); // CPU 직접 그리기(요소마다 PSO · 스트림 · 루트 행렬)
            }
        }
        context.endRenderPass();
        return bAllDrawn;
    }
} // namespace sw
