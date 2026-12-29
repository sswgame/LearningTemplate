/**
 * @file FrameExtensionPasses.cpp
 * @brief 모듈 렌더 확장의 프레임 받아들이기 — 확장 훅 · 프록시 요소 모으기, 패스 선언 검사, 프로그램 PSO · 임시 텍스처 · 요소 메시 준비입니다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Extension/FrameExtensionPasses.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Renderer/Extension/RenderExtensionRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/Resource/TransientAttachmentPool.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

namespace sw
{
    namespace
    {
        struct FrameExtensionPassesInternal
        {
            /** @brief 두 선언이 검사 결과가 같은 선언인지(검사가 읽는 칸이 모두 같은지) 봅니다. */
            static bool isSameDeclaration( const ExtensionPassParams& lhs, const ExtensionPassParams& rhs )
            {
                const bool bSameProgram = lhs._program._shaderPath == rhs._program._shaderPath && lhs._program._bCullBack == rhs._program._bCullBack &&
                                          lhs._program._bDepthWrite == rhs._program._bDepthWrite && lhs._program._bBlend == rhs._program._bBlend;
                const bool bSameReads   = lhs._listRead.size() == rhs._listRead.size() &&
                                          std::equal( lhs._listRead.begin(), lhs._listRead.end(), rhs._listRead.begin(), []( const ExtensionPassParams::Read& a, const ExtensionPassParams::Read& b )
                { return a._attachment == b._attachment && a._role == b._role; } );
                return lhs._name == rhs._name && lhs._injectionPoint == rhs._injectionPoint && lhs._listWrite == rhs._listWrite && lhs._depthAttachment == rhs._depthAttachment && bSameReads &&
                       bSameProgram;
            }

            /** @brief 두 임시 텍스처 요청 목록의 이름 · 포맷(검사가 읽는 칸)이 같은지 봅니다. */
            static bool isSameTextureNames( const vector<ExtensionTextureDesc>& listLhs, const vector<ExtensionTextureDesc>& listRhs )
            {
                return listLhs.size() == listRhs.size() && std::equal( listLhs.begin(), listLhs.end(), listRhs.begin(), []( const ExtensionTextureDesc& a, const ExtensionTextureDesc& b )
                { return a._name == b._name && a._format == b._format; } );
            }
        };
    } // namespace

    FrameExtensionPasses::FrameExtensionPasses( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, FramePSOManager& psoManager )
        : _pDevice{ pDevice }
        , _pipeline{ pipeline }
        , _psoManager{ psoManager }
    {
    }

    ExtensionPassAttachmentIndex ExtensionPassAttachmentIndex::make( const ExtensionPassParams& params, const RenderPipelineDesc& pipelineDesc )
    {
        ExtensionPassAttachmentIndex result{};
        result._listRead.reserve( params._listRead.size() );
        for ( const ExtensionPassParams::Read& read : params._listRead )
        {
            result._listRead.push_back( pipelineDesc.findAttachmentIndex( read._attachment ) );
        }
        result._listWrite.reserve( params._listWrite.size() );
        for ( const hashed_string& write : params._listWrite )
        {
            result._listWrite.push_back( pipelineDesc.findAttachmentIndex( write ) );
        }
        if ( params._depthAttachment.empty() == false )
            result._depth = pipelineDesc.findAttachmentIndex( params._depthAttachment );
        return result;
    }

    void FrameExtensionPasses::logFailureOnce( const utf8* pType, string_view name, const char* pReason )
    {
        StringBuilder<constant::buffer::kMax256> key;
        key.appendFormat( "%#:%#:%#", pType, name, pReason );
        RenderExtensionRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderExtensionRegistrySubsystem>();
        if ( pRegistry == nullptr || pRegistry->recordFailureOnce( key.view() ) )
            SW_LOG_ERROR_ID( "RenderExtension.Failed", "Extension render: %# '%#'", pReason, name );
    }

    const Mesh* FrameExtensionPasses::findMesh( const hashed_string& meshID ) const
    {
        const auto it = _mapMesh.find( meshID );
        return it != _mapMesh.end() ? it->second.get() : nullptr;
    }

    bool FrameExtensionPasses::collectFrame( RenderExtensionRegistrySubsystem& registry, uint32 outputWidth, uint32 outputHeight )
    {
        releaseFrame();
        if ( _pDevice == nullptr )
            return false;

        // 1) 프록시 갱신 적용 → 확장 선언 복사 → 프록시 요소. 모두 모듈 코드이고 렌더 스레드의 모듈 구간(ScopedExtensionRender) 안이다.
        registry.applyPendingProxyUpdates();
        // 파이프라인이 확장 셰이더를 하나도 선언하지 않았으면 확장 패스를 받지 않는 파이프라인이다 — 이번 프레임 확장은 쉬고 오류가 아니다
        // (언리얼 SceneViewExtension 의 IsActiveThisFrame). 선언한 파이프라인에서 목록에 빠진 셰이더는 아래 2) 가 오류로 알린다(쿠킹되지 않는다).
        if ( _pipeline.getDesc()._listExtensionShader.empty() )
            return false;
        const IExtensionSceneProxy::FrameContext frameInfo{ outputWidth, outputHeight };
        // 등록 때 받은 선언이다 — 등록 · 해제가 없으면 지난 합본을 그대로 쓴다. 해제는 이 모듈 구간(ScopedExtensionRender)이 끝나기를 기다리므로 합본은 구간 안에서 바뀌지 않는다.
        registry.refreshDeclarations();
        const ExtensionPassBuilder& builder = registry.getDeclarations();
        _pDeclaration                       = &builder;
        registry.copyProxies( _listScratchProxy );
        for ( const IExtensionSceneProxy* pProxy : _listScratchProxy )
        {
            pProxy->collectDrawElements( _drawCollector, frameInfo );
        }
        for ( const ExtensionDrawElement& element : _drawCollector.getElements() )
        {
            (void)resolveMesh( element._mesh ); // 메시는 기록 전에 읽고 올린다(기록 중에는 표를 읽기만 한다)
        }

        // 2) 패스 선언을 검사한다. 어긋난 패스는 이유를 한 번 남기고 넣지 않는다(다른 첨부 · 셰이더로 대신 그리지 않는다).
        //    실행 콜백은 프레임마다 새로 와서 결과를 통째로 다시 쓸 수 없다 — 선언 검사(첨부 포맷 찾기 · 이름 intern · 선언 해시)만 선언이 그대로면 지난 결과를 쓴다.
        refreshPassChecks();

        // 2-1) 선언을 검사해 받아들일 패스를 모은다. 프로그램 PSO 는 아래 2-2 가 셰이더를 한 번에 데운 뒤 2-3 이 차례로 만든다.
        vector<AcceptedPass>&                      listAccepted = _listScratchAccepted;
        const vector<ExtensionPassBuilder::Entry>& listEntry    = builder.getEntries();
        // 받아들인 패스가 검사 결과의 선언 첨부 번호를 가리키므로, 이 구간 안에서 검사 목록이 자라 옮겨지지 않게 미리 키운다.
        if ( _listPassCheck.size() < listEntry.size() )
            _listPassCheck.resize( listEntry.size() );
        for ( size_t entryIndex = 0; entryIndex < listEntry.size(); ++entryIndex )
        {
            const ExtensionPassBuilder::Entry& entry  = listEntry[entryIndex];
            const ExtensionPassParams&         params = entry._params;
            if ( params._name.empty() )
            {
                logFailureOnce( "pass", params._name, "pass has no name" );
                continue;
            }
            const PassDeclarationCheck& check = updatePassCheck( entryIndex, params );
            if ( ContainerUtil::containsIf( listAccepted, [&]( const AcceptedPass& existing )
            { return existing._pass._graphName == check._graphName; } ) )
            {
                logFailureOnce( "pass", params._name, "pass name is declared twice" );
                continue;
            }
            if ( entry._execute.isBound() == false )
            {
                logFailureOnce( "pass", params._name, "pass has no execute callback" );
                continue;
            }
            if ( check._pFailure != nullptr )
            {
                logFailureOnce( "pass", params._name, check._pFailure );
                continue;
            }

            AcceptedPass& accepted           = listAccepted.emplace_back();
            accepted._pass._graphName        = check._graphName;
            accepted._pass._colorTarget      = check._colorTarget;
            accepted._pass._depthTarget      = check._depthTarget;
            accepted._pass._pParams          = &params;
            accepted._pass._pAttachmentIndex = &check._attachmentIndex;
            accepted._pass._pExecute         = &entry._execute;
            accepted._colorFormat            = check._colorFormat;
            accepted._declarationHash        = check._declarationHash;
        }

        // 2-2) 처음 보는 프로그램의 셰이더를 워커가 한 번에 데운다 — 렌더 스레드가 하나씩 컴파일하지 않는다(`FramePSOManager::createPassPSOs` 와 같은 모양).
        vector<RHIPipelineStateDesc>& listProgramDesc = _listScratchProgramDesc;
        listProgramDesc.clear();
        for ( const AcceptedPass& accepted : listAccepted )
        {
            const ExtensionPassParams& params = *accepted._pass._pParams;
            if ( params._program._shaderPath.empty() == false )
                listProgramDesc.push_back( params._program.makePSODesc( accepted._colorFormat, params._depthAttachment.empty() == false ) );
        }
        _psoManager.warmGraphicsShaders( listProgramDesc );

        // 2-3) 프로그램 PSO 를 차례로 만들고(드라이버 생성은 직렬이다) 받아들인다.
        uint64 signature{ 0 };
        size_t programIndex{ 0 }; // 2-2 가 프로그램이 있는 패스마다 차례로 지은 서술(같은 조건) — 다시 짓지 않는다
        for ( AcceptedPass& accepted : listAccepted )
        {
            ExtensionFramePass&        pass   = accepted._pass;
            const ExtensionPassParams& params = *pass._pParams;
            if ( params._program._shaderPath.empty() == false )
            {
                pass._pso = _psoManager.getOrCreateGlobalPSO( listProgramDesc[programIndex++], "extension program" );
                if ( pass._pso == nullptr )
                {
                    logFailureOnce( "pass", params._name, "pass program PSO could not be created" );
                    continue;
                }
            }
            signature = Hash::compute<HashAlgorithm::Local>( signature, accepted._declarationHash ); // 선언 해시는 검사 결과와 함께 다시 쓴다(글을 프레임마다 해시하지 않는다)
            _listPass.push_back( pass );
        }
        if ( _listPass.empty() == false )
            _frameSignature = signature != 0 ? signature : 1ull; // 0 은 "모듈 패스 없음" 이다

        // 3) 선언이 그래프에 묶인 것과 다르면(처음 · 확장 등록 · 해제 · 선언 변경) 다음 `registerPassCallbacks` 가 모듈 노드를 새로 넣는다.
        return _frameSignature != _boundSignature;
    }

    void FrameExtensionPasses::refreshPassChecks()
    {
        // 검사는 파이프라인의 첨부 포맷 · 확장 셰이더 목록과 이번 프레임의 임시 텍스처 이름 · 포맷을 읽는다 — 하나라도 바뀌면 지난 결과를 모두 버린다(핫 리로드 포함).
        const RenderPipelineDesc&           desc            = _pipeline.getDesc();
        const bool                          bSameAttachment = _listCheckedAttachment.size() == desc._listAttachment.size() &&
                                                              std::equal( _listCheckedAttachment.begin(), _listCheckedAttachment.end(), desc._listAttachment.begin(),
                                                                          []( const RenderPassAttachment& a, const RenderPassAttachment& b )
        { return a._name == b._name && a._format == b._format && a._sampleCount == b._sampleCount; } );
        const bool                          bSameShader     = _listCheckedShader == desc._listExtensionShader;
        const vector<ExtensionTextureDesc>& listTexture     = _pDeclaration->getTextures();
        const bool                          bSameTexture    = FrameExtensionPassesInternal::isSameTextureNames( _listCheckedTexture, listTexture );
        const bool                          bSameInputs     = bSameShader && bSameTexture;
        if ( bSameAttachment && bSameInputs )
            return;
        _listPassCheck.clear();
        _listCheckedAttachment = desc._listAttachment;
        _listCheckedShader     = desc._listExtensionShader;
        _listCheckedTexture    = listTexture;
    }

    const FrameExtensionPasses::PassDeclarationCheck& FrameExtensionPasses::updatePassCheck( size_t entryIndex, const ExtensionPassParams& params )
    {
        // 선언은 보통 프레임마다 같은 차례로 온다 — 같은 자리의 지난 결과와 선언이 같으면 그것을 쓴다.
        if ( entryIndex < _listPassCheck.size() && FrameExtensionPassesInternal::isSameDeclaration( _listPassCheck[entryIndex]._params, params ) )
            return _listPassCheck[entryIndex];
        SW_ASSERT( entryIndex < _listPassCheck.size() ); // collectFrame 이 선언 수만큼 미리 키웠다
        PassDeclarationCheck& check = _listPassCheck[entryIndex];
        check                       = validatePassDeclaration( params );
        return check;
    }

    bool FrameExtensionPasses::tryGetAttachmentFormat( const hashed_string& name, RHIFormat& outFormat ) const
    {
        // 파이프라인 XML 의 첨부를 먼저 보고, 없으면 이번 프레임의 임시 텍스처 요청을 본다.
        if ( name.empty() )
            return false;
        const RenderPassAttachment* pAttachment = _pipeline.getDesc().findAttachment( name );
        if ( pAttachment != nullptr )
        {
            outFormat = pAttachment->_format;
            return true;
        }
        for ( const ExtensionTextureDesc& texture : _pDeclaration->getTextures() )
        {
            if ( texture._name == name )
            {
                outFormat = texture._format;
                return true;
            }
        }
        return false;
    }

    FrameExtensionPasses::PassDeclarationCheck FrameExtensionPasses::validatePassDeclaration( const ExtensionPassParams& params ) const
    {
        // 차례는 예전 검사와 같다 — 첫 어긋남이 이유다. 이름 · 중복 · 실행 콜백은 부르는 쪽이 본다(다른 패스 · 이번 프레임 콜백에 기댄다).
        PassDeclarationCheck check{};
        check._params          = params;
        check._attachmentIndex = ExtensionPassAttachmentIndex::make( params, _pipeline.getDesc() );
        StringBuilder<constant::buffer::kMax256> graphName;
        graphName.appendFormat( "%#%#", ExtensionPassBuilder::kNamePrefix, params._name );
        check._graphName       = hashed_string( graphName.c_str() );
        check._declarationHash = Hash::compute<HashAlgorithm::Local>( check._graphName.getHash(), static_cast<uint64>( params._injectionPoint ) );
        // 이름 해시는 대소문자를 무시한다(빈 이름은 0).
        for ( const ExtensionPassParams::Read& read : params._listRead )
        {
            check._declarationHash = Hash::compute<HashAlgorithm::Local>( check._declarationHash, static_cast<uint64>( read._attachment.getHash() ) );
            check._declarationHash = Hash::compute<HashAlgorithm::Local>( check._declarationHash, static_cast<uint64>( read._role ) );
        }
        for ( const hashed_string& write : params._listWrite )
        {
            check._declarationHash = Hash::compute<HashAlgorithm::Local>( check._declarationHash, static_cast<uint64>( write.getHash() ) );
        }
        check._declarationHash = Hash::compute<HashAlgorithm::Local>( check._declarationHash, static_cast<uint64>( params._depthAttachment.getHash() ) );

        if ( params._listWrite.empty() )
        {
            check._pFailure = "pass writes nothing (it needs a color target)";
            return check;
        }
        // 프로그램 PSO 는 단일 샘플이고(`ExtensionProgramDesc::makePSODesc`) 멀티샘플 첨부는 셰이더가 읽지 못한다.
        const auto isMultisample = [this]( const hashed_string& name )
        {
            const RenderPassAttachment* const pAttachment = _pipeline.getDesc().findAttachment( name );
            return pAttachment != nullptr && pAttachment->isMultisample();
        };
        const bool bReadsMultisample  = ContainerUtil::containsIf( params._listRead, [&isMultisample]( const ExtensionPassParams::Read& read )
        { return isMultisample( read._attachment ); } );
        const bool bMultisampleTarget = ContainerUtil::containsIf( params._listWrite, isMultisample ) || isMultisample( params._depthAttachment );
        if ( bReadsMultisample || bMultisampleTarget )
        {
            check._pFailure = "모듈 패스는 멀티샘플 첨부를 읽거나 쓸 수 없다(푼 단일 샘플 첨부를 쓴다)";
            return check;
        }
        for ( size_t readIndex = 0; readIndex < params._listRead.size(); ++readIndex )
        {
            const ExtensionPassParams::Read& read = params._listRead[readIndex];
            RHIFormat                        readFormat{ RHIFormat::Unknown };
            if ( tryGetAttachmentFormat( read._attachment, readFormat ) == false || VectorUtil::contains( params._listWrite, read._attachment ) )
            {
                check._pFailure = "pass reads an unknown attachment, or reads and writes the same one";
                return check;
            }
            // 역할 하나가 칸 하나다(에뮬 SW_EMULATION_SLOT_<역할> · 네이티브 g_<역할>Index). 같은 역할을 둘 읽으면 뒤 첨부가 앞을 덮어 앞 읽기는 배리어만 남는다.
            for ( size_t earlier = 0; earlier < readIndex; ++earlier )
            {
                if ( params._listRead[earlier]._role == read._role )
                {
                    check._pFailure = "pass reads two attachments with the same role (one role is one shader slot)";
                    return check;
                }
            }
        }
        bool bHasColor{ false };
        for ( const hashed_string& write : params._listWrite )
        {
            RHIFormat writeFormat{ RHIFormat::Unknown };
            if ( tryGetAttachmentFormat( write, writeFormat ) == false )
            {
                check._pFailure = "pass writes an unknown attachment (the swapchain cannot be written)";
                return check;
            }
            if ( bHasColor == false && RHIFormatInfo::isDepth( writeFormat ) == false )
            {
                bHasColor          = true;
                check._colorFormat = writeFormat;
                check._colorTarget = write;
            }
        }
        if ( bHasColor == false )
        {
            check._pFailure = "pass writes no color attachment";
            return check;
        }
        if ( params._depthAttachment.empty() == false )
        {
            RHIFormat depthFormat{ RHIFormat::Unknown };
            if ( tryGetAttachmentFormat( params._depthAttachment, depthFormat ) == false || RHIFormatInfo::isDepth( depthFormat ) == false )
            {
                check._pFailure = "pass depth attachment is unknown or not a depth format";
                return check;
            }
            check._depthTarget = params._depthAttachment;
        }
        if ( params._program._shaderPath.empty() == false && VectorUtil::contains( _pipeline.getDesc()._listExtensionShader, params._program._shaderPath ) == false )
            check._pFailure = "pass program shader is not in the pipeline _listExtensionShader (it would not be cooked)";
        return check;
    }

    void FrameExtensionPasses::releaseFrame()
    {
        // 모듈이 넣은 콜백(람다)의 소멸 코드는 모듈에 있다 — 모듈 구간(ScopedExtensionRender) 안에서 놓는다. 그래프 노드(이름뿐)는 남아도 모듈 코드를 가리키지 않는다.
        _listPass.clear();
        _listScratchAccepted.clear();
        _listScratchProgramDesc.clear();
        _drawCollector.clear();
        _pDeclaration   = nullptr;
        _frameSignature = 0;
    }

    void FrameExtensionPasses::allocateTextures( FrameViewTarget& view ) const
    {
        const bool bNoDeclaration = _pDevice == nullptr || _pDeclaration == nullptr;
        if ( bNoDeclaration || view._transientPool.hasSize() == false )
            return;
        for ( const ExtensionTextureDesc& texture : _pDeclaration->getTextures() )
        {
            const hashed_string& name = texture._name;
            if ( view._transientPool.contains( name ) )
                continue;
            // 확장 텍스처는 클리어 값 하나를 적는다 — 깊이 형식이면 그 첫 성분이 깊이다.
            RHIAttachmentOps ops{};
            ops._clearColor = texture._clearColor;
            ops._clearDepth = texture._clearColor._x;
            (void)view._transientPool.allocate( _pDevice, name, texture._format, RHIFormatInfo::isDepth( texture._format ), ops, RenderResolutionSpace::Render,
                                                texture._resolutionDivisor ); // 확장 패스의 첨부는 장면(렌더 공간) 몫이다
        }
    }

    Mesh* FrameExtensionPasses::resolveMesh( const hashed_string& meshID )
    {
        shared_ptr<Mesh> pMesh;
        const auto       it = _mapMesh.find( meshID );
        if ( it != _mapMesh.end() )
        {
            pMesh = it->second;
        }
        else
        {
            // 철자는 `MeshComponent::_meshID` 와 같다. `.mesh` 경로는 워커가 읽고, 다 읽을 때까지 그 요소는 그리지 않는다(렌더 스레드가 디스크를 기다리지 않게 —
            // 언리얼 · 유니티도 메시 스트리밍이 끝나기 전 프레임은 그 드로를 빼거나 낮은 LOD 로 둔다). 내장 도형은 빈 핸들이라 바로 만든다. 메시 캐시는 약한 참조라 렌더러가 쥔다.
            auto loadIt = _mapMeshLoad.find( meshID );
            if ( loadIt == _mapMeshLoad.end() )
                loadIt = _mapMeshLoad.insert_or_assign( meshID, MeshCache::requestAssetPath( meshID.view(), MeshCPUAccess::ReleaseAfterUpload ) ).first;
            if ( loadIt->second.isLoading() )
                return nullptr;
            pMesh = MeshCache::resolveRequested( loadIt->second, meshID.view() );
            _mapMeshLoad.erase( loadIt );
            if ( pMesh == nullptr )
            {
                logFailureOnce( "mesh", meshID.view(), "draw element mesh could not be loaded - the element is not drawn" );
                return nullptr;
            }
            _mapMesh.insert_or_assign( meshID, pMesh );
        }
        if ( pMesh->getRenderData().initRHI( _pDevice ) == false )
        {
            logFailureOnce( "meshgpu", meshID.view(), "draw element mesh could not be uploaded - the element is not drawn" );
            return nullptr;
        }
        return pMesh.get();
    }
} // namespace sw
