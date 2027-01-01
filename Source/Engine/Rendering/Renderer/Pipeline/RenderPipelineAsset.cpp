#include "pch.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/Color.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetCookPath.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Rendering/Graphics/Material/RenderBlendPreset.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /**
     * @brief 여러 파이프라인이 함께 쓰는 묶음 서술입니다(첨부 · 프레임 자원 · 프레임 패스). 파이프라인이 `_listRenderFeatureRef` 로 가져옵니다.
     * @details 뷰 그래프(`_listPass`)는 RenderPipelineDesc 가 담당한다. 프레임 패스는 셰이딩 방식과 무관해 포워드 · 디퍼드가 한 벌을 나눈다(`frame_compute.renderfeature.xml`).
     */
    REFLECT()
    struct RenderFeatureDesc
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _name;

        PROPERTY()
        vector<RenderPassAttachment> _listAttachment;

        PROPERTY()
        vector<RenderGraphResourceDesc> _listResource;

        PROPERTY()
        vector<RenderGraphPassDesc> _listFramePass;
    };

    const RenderPassAttachment* RenderPipelineDesc::findAttachment( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&RenderPassAttachment::_name>( _listAttachment, name );
    }

    optional<uint32> RenderPipelineDesc::findAttachmentIndex( const hashed_string& name ) const
    {
        const optional<size_t> index = VectorUtil::findIndexBy<&RenderPassAttachment::_name>( _listAttachment, name );
        return index.has_value() ? optional<uint32>{ static_cast<uint32>( *index ) } : optional<uint32>{};
    }

    bool RenderPipelineAsset::load( const AssetID& assetID, SerializeFormat format )
    {
        if ( format != SerializeFormat::XML )
        {
            SW_LOG_ERROR_ID( "RenderPipelineAsset.UnsupportedFormat", "RenderPipelineAsset '%#' reads XML only.", assetID.view() );
            return false;
        }
        // 합치기 · 검사가 서술을 고치므로 새 에셋에서 다 끝낸 뒤에만 옮긴다(`finishLoad`).
        RenderPipelineAsset staged;
        if ( ReflectedXMLFile::loadDesc( assetID, staged._desc ) == false || staged.finishLoad( assetID.view() ) == false )
            return false;
        applyStaged( staged );
        return true;
    }

    bool RenderPipelineAsset::loadFromFile( const AbsolutePath& diskPath )
    {
        RenderPipelineAsset staged;
        if ( ReflectedXMLFile::loadDescFromDiskFile( diskPath, staged._desc ) == false || staged.finishLoad( diskPath.str() ) == false )
            return false;
        applyStaged( staged );
        return true;
    }

    void RenderPipelineAsset::applyStaged( RenderPipelineAsset& staged )
    {
        _desc            = std::move( staged._desc );
        _lookup          = staged._lookup;
        _pCompactVariant = std::move( staged._pCompactVariant );
    }

    void RenderPipelineAsset::replaceDesc( RenderPipelineDesc desc )
    {
        _desc = std::move( desc );
        _pCompactVariant.reset(); // 옛 서술의 판이다
        rebuildPassSlots();
    }

    void RenderPipelineAsset::rebuildPassSlots()
    {
        _lookup = PassLookup{};
        // 종류마다 칸 하나다 — 칸 수는 기동이 읽어 둔 종류 표의 줄 수다(표가 데이터라 컴파일 때 정해지지 않는다).
        const size_t typeCount = RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType.size();
        _lookup._listTypeSlot.assign( typeCount, PassSlot{} );
        _lookup._listFrameTypeSlot.assign( typeCount, PassSlot{} );
        for ( size_t passIndex = 0; passIndex < _desc._listPass.size(); ++passIndex )
        {
            const RenderGraphPassDesc& pass = _desc._listPass[passIndex];
            // 표에 없는 종류 이름은 칸이 없다 — 검증(`validatePassTypesKnown`)이 로드 오류로 보고한다.
            const RenderPassTypeInfo* const pType = RenderPassTypeInfo::tryGet( pass._type );
            if ( pType != nullptr )
                _lookup._listTypeSlot[pType->getIndex()].add( passIndex );
            const bool   bShadowDepthRole   = pType != nullptr && pType->hasRule( RenderPassRule::ShadowDepthRole );
            const bool   bBlendableLocation = pType != nullptr && pType->hasRule( RenderPassRule::BlendableLocation );
            const size_t depthRoleIndex     = static_cast<size_t>( pass._resolvedDepthRole );
            if ( bShadowDepthRole && depthRoleIndex < static_cast<size_t>( EngineTextureRole::Count ) )
                _lookup._arrShadowDepthRoleSlot[depthRoleIndex].add( passIndex );
            if ( bBlendableLocation && pass._blendableLocation < PostProcessBlendableLocation::Count )
                _lookup._arrBlendableSlot[pass._blendableLocation].add( passIndex );
            if ( pass.usesTonemap() )
                _lookup._tonemapSlot.add( passIndex );
            if ( pass._bTemporalJitter != SW_FALSE )
                _lookup._temporalJitterSlot.add( passIndex );
            if ( pType != nullptr && pType->usesDeferredTiles() )
                _lookup._deferredTileSlot.add( passIndex );
        }
        for ( const RenderPassAttachment& attachment : _desc._listAttachment )
        {
            _lookup._bHasOutputSpaceAttachment = _lookup._bHasOutputSpaceAttachment || attachment._resolutionSpace == RenderResolutionSpace::Output;
        }
        for ( size_t passIndex = 0; passIndex < _desc._listFramePass.size(); ++passIndex )
        {
            const RenderPassTypeInfo* const pType = RenderPassTypeInfo::tryGet( _desc._listFramePass[passIndex]._type );
            if ( pType != nullptr )
                _lookup._listFrameTypeSlot[pType->getIndex()].add( passIndex );
        }
    }

    bool RenderPipelineAsset::finishLoad( string_view sourcePath )
    {
        if ( mergeRenderPassRefs( sourcePath ) == false )
            return false;
        // 좁은 형식 판은 검사가 해석 값을 채우기 전의 서술에서 짓는다.
        shared_ptr<RenderPipelineAsset> pCompact;
        for ( size_t attachmentIndex = 0; attachmentIndex < _desc._listAttachment.size(); ++attachmentIndex )
        {
            const RHIFormat compactFormat = _desc._listAttachment[attachmentIndex]._compactFormat;
            // 컴퓨트 구현이 RW 로 쓰는 첨부는 좁히지 않는다 — 좁은 색 형식의 저장 이미지는 Vulkan 필수가 아니다.
            if ( compactFormat == RHIFormat::Unknown || RenderGraphPassDesc::isUnorderedAccessAttachment( _desc._listPass, _desc._listAttachment[attachmentIndex]._name, true ) )
                continue;
            if ( pCompact == nullptr )
            {
                pCompact        = make_shared<RenderPipelineAsset>();
                pCompact->_desc = _desc;
            }
            pCompact->_desc._listAttachment[attachmentIndex]._format = compactFormat;
        }
        // 검증 오류가 하나라도 있으면 로드 실패다. 선언하지 않은 첨부 · 모르는 패스 타입이 렌더러까지 가면 렌더러가 코드의 이름 · 포맷으로 짐작해야 한다.
        uint32 issueCount = validate( sourcePath );
        // 좁은 판도 같은 규칙을 지난다 — 설정을 켠 기기에서야 드러나면 안 된다. 원래 판이 틀렸으면 같은 오류를 두 번 내지 않는다.
        if ( issueCount == 0 && pCompact != nullptr )
        {
            // 복사 패스의 출력은 원본의 형식을 따른다 — 블릿은 형식을 바꾸지 못하고(`RHICheckedTextureBlit`), 같은 사본(SceneColorCopy)도 원본이 파이프라인마다 다르다.
            // 패스 해석 값은 위 검사가 채운 원래 판에서 읽는다(두 판은 패스가 같다).
            for ( const RenderGraphPassDesc& pass : _desc._listPass )
            {
                if ( RenderPassTypeInfo::find( pass._type ).isSourceCopy() == false )
                    continue;
                const RenderGraphPassDesc::ResolvedAttachment* const pInput  = pass.findInputByRole( EngineTextureRole::SourceColor );
                const RenderPassAttachment* const                    pSource = pInput != nullptr ? pCompact->_desc.findAttachment( pInput->_attachment ) : nullptr;
                if ( pSource == nullptr )
                    continue;
                for ( const uint32 outputIndex : pass._listResolvedOutputIndex )
                {
                    pCompact->_desc._listAttachment[outputIndex]._format = pSource->_format;
                }
            }
            StringBuilder<constant::buffer::kMax512> compactPathBuilder;
            compactPathBuilder.appendFormat( "%# (_compactFormat)", sourcePath );
            issueCount       = pCompact->validate( compactPathBuilder.view() );
            _pCompactVariant = std::move( pCompact );
        }
        if ( issueCount > 0 )
        {
            SW_LOG_ERROR_ID( "RenderPipelineAsset.PipelineIssueNotLoaded", "'%#' has %# pipeline issue(s) - not loaded", sourcePath, issueCount );
            return false;
        }
        SW_LOG_INFO_ID( "RenderPipelineAsset.LoadedModelAttachmentsPasses", "Loaded '%#' (model=%#, attachments=%#, passes=%#)", _desc._name, EnumNameCache::getEnumName( _desc._shadingModel ), _desc._listAttachment.size(),
                        _desc._listPass.size() );
        return true;
    }

    bool RenderPipelineAsset::hasFramePass( RenderPassTypeKey type ) const
    {
        return PassLookup::getTypeSlot( _lookup._listFrameTypeSlot, RenderPassTypeInfo::find( type ) )._count > 0;
    }

    bool RenderPipelineAsset::hasPass( RenderPassTypeKey type ) const
    {
        return PassLookup::getTypeSlot( _lookup._listTypeSlot, RenderPassTypeInfo::find( type ) )._count > 0;
    }

    namespace
    {
        /** @brief 읽은 서술에서 실행이 쓰는 값(`_resolved*` · 패스 고르기 · 렌더 패스 묶음 · 버릴 첨부)을 채우는 해석 단계입니다. 문제는 알리지 않는다 — 검사는 규칙(RenderPipelineAssetRules.cpp)의 일이다. */
        struct RenderPipelineAssetInternal
        {
            /** @brief 래스터 렌더 패스를 여는 뷰 패스면 true 입니다. 컴퓨트 구현 · 복사만 하는 패스 · 기록 출력(끝에 복사한다)이 있는 패스는 렌더 패스를 이어 줄 수 없다. */
            static bool canShareRenderPass( const RenderGraphPassDesc& pass )
            {
                const RenderPassTypeInfo& info          = RenderPassTypeInfo::find( pass._type );
                const bool                bComputePass  = info.isComputePass() || pass._implementation == RenderPassExecutionMode::Compute;
                const bool                bDrawsNothing = bComputePass || info.isSourceCopy();
                if ( info.isViewPass() == false || bDrawsNothing )
                    return false;
                return VectorUtil::allOf( pass._listResolvedColorOutput, []( const RenderGraphPassDesc::ResolvedAttachment& output )
                { return output._historyResource.empty(); } );
            }

            /** @brief @p pass 가 @p listAttachment 중 하나를 텍스처로 읽으면 true 입니다(자기가 첨부로 여는 이름의 입력 선언은 읽기 · 쓰기 순서일 뿐이다 — 그래프가 쓰기 하나로 합친다). */
            static bool usesAnyAttachmentAsTexture( const RenderGraphPassDesc& pass, const vector<hashed_string>& listAttachment )
            {
                return ContainerUtil::containsIf( pass._listResolvedInput, [&pass, &listAttachment]( const RenderGraphPassDesc::ResolvedAttachment& input )
                { return pass.usesAttachmentAsTarget( input._attachment ) == false && VectorUtil::contains( listAttachment, input._attachment ); } );
            }

            /** @brief @p name 을 쓰는(출력으로 선언한) 패스 수입니다. */
            static uint32 countWriters( const vector<RenderGraphPassDesc>& listPass, const hashed_string& name )
            {
                uint32 count = 0;
                for ( const RenderGraphPassDesc& pass : listPass )
                {
                    count += VectorUtil::contains( pass._listOutput, name ) ? 1u : 0u;
                }
                return count;
            }

            /** @brief 패스마다 `_bSelectable` · `_bConsumed` · `_bDrawsOverEarlierPass` 를 정합니다(뜻은 `RenderGraphPassDesc` 칸). 해석한 첨부 · 입력(위의 2)을 본다. */
            static void resolvePassSelection( RenderPipelineDesc& desc )
            {
                // 선언한 첨부마다 "앞의 늘 도는 패스가 썼다" 입니다 — 선언 차례가 도는 차례다(읽는 쪽은 쓰는 쪽보다 뒤에 선언한다).
                vector<uint8> listWrittenByAlwaysPass;
                listWrittenByAlwaysPass.assign( desc._listAttachment.size(), SW_FALSE );
                const auto isWrittenByAlwaysPass = [&listWrittenByAlwaysPass]( uint32 attachmentIndex )
                { return listWrittenByAlwaysPass[attachmentIndex] == SW_TRUE; };
                for ( RenderGraphPassDesc& pass : desc._listPass )
                {
                    const RenderPassTypeInfo& info                = RenderPassTypeInfo::find( pass._type );
                    const bool                bEffectType         = info.isGenericFullscreen() || info.shouldBypassToSource() || info.shouldCullWhenUnconsumed();
                    const bool                bWritesHistory      = ContainerUtil::containsIf( pass._listResolvedColorOutput, []( const RenderGraphPassDesc::ResolvedAttachment& output )
                    { return output._historyResource.empty() == false; } );
                    const bool                bSideEffects        = info.hasSideEffects() || info.isOutputPass() || info.writesDepth() || bWritesHistory;
                    const bool                bKeptForSideEffects = bEffectType == false && bSideEffects;
                    const bool                bHasColorOutput     = pass._listResolvedColorOutput.empty() == false;
                    const bool                bSoleWriter         = VectorUtil::allOf( pass._listResolvedColorOutput, [&desc]( const RenderGraphPassDesc::ResolvedAttachment& output )
                    { return countWriters( desc._listPass, output._attachment ) == 1; } );
                    pass._bSelectable                             = ( bKeptForSideEffects == false && bHasColorOutput && bSoleWriter ) ? SW_TRUE : SW_FALSE;

                    // 깊이 첨부는 읽기만 해도 렌더 패스에 걸려 첫 사용이 지운다 — 쓰는 첨부로 센다. 뒤 패스의 근거가 되는 쓰기는 꺼지지 않는 패스의 선언한 출력뿐이다.
                    // 반응 마스크는 프레임마다의 것이라 앞 쓰기가 필요 없다 — 쓰는 패스가 빠진 프레임은 첨부를 비운다(`FrameViewResources::applyViewPassSelection`).
                    const auto isKeptWithoutPass = [&desc, &isWrittenByAlwaysPass]( uint32 attachmentIndex )
                    { return desc._listAttachment[attachmentIndex]._resolvedRole == EngineTextureRole::Reactive || isWrittenByAlwaysPass( attachmentIndex ); };
                    const bool bDepthWritten    = pass._resolvedDepthIndex.has_value() == false || isWrittenByAlwaysPass( *pass._resolvedDepthIndex );
                    pass._bDrawsOverEarlierPass = ( bDepthWritten && VectorUtil::allOf( pass._listResolvedOutputIndex, isKeptWithoutPass ) ) ? SW_TRUE : SW_FALSE;
                    if ( pass._bSelectable == SW_FALSE && info.isEnabledInEveryView() )
                    {
                        for ( const uint32 outputIndex : pass._listResolvedOutputIndex )
                        {
                            listWrittenByAlwaysPass[outputIndex] = SW_TRUE;
                        }
                    }

                    bool bConsumed = false;
                    for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
                    {
                        for ( const RenderGraphPassDesc& other : desc._listPass )
                        {
                            const bool bReads = ContainerUtil::containsIf( other._listResolvedInput, [&output]( const RenderGraphPassDesc::ResolvedAttachment& input )
                            { return input._attachment == output._attachment; } );
                            bConsumed         = bConsumed || ( &other != &pass && bReads );
                        }
                    }
                    pass._bConsumed = bConsumed ? SW_TRUE : SW_FALSE;
                }
            }

            /**
             * @brief 렌더 패스 묶음을 정합니다(`RenderGraphPassDesc::_bSuspendRenderPass`). 패스의 첨부를 다음으로 여는 패스(다음 오프너)가 같은 첨부 집합 · 차례이고 그 첨부를 텍스처로 읽지 않으면 켠다.
             * @details 사이에서 그 첨부를 읽기만 하는 패스는 건너뛴다 — 그 패스가 도는 프레임은 읽기 전이가 기록 앞에서 패스를 닫고, 돌지 않는 프레임(볼륨 구름이 없는 씬)은 잇는다.
             *          선언 차례로 보는 예측이고 실행 차례 · 뷰마다 빠지는 패스는 기록(`IRHICommandContext::canResumeRenderPass`)이 다시 본다. 언리얼 RDG 는 컴파일 때 같은 판정
             *          (같은 렌더 타깃, 사이에 배리어 없음)으로 이웃 래스터 패스의 끝 · 시작을 건너뛴다.
             */
            static void resolveRenderPassGroups( RenderPipelineDesc& desc )
            {
                vector<hashed_string> listAttachment;
                vector<hashed_string> listNextAttachment;
                for ( size_t passIndex = 0; passIndex < desc._listPass.size(); ++passIndex )
                {
                    RenderGraphPassDesc& pass = desc._listPass[passIndex];
                    pass._bSuspendRenderPass  = SW_FALSE;
                    pass.collectOpenedAttachments( listAttachment );
                    if ( listAttachment.empty() || canShareRenderPass( pass ) == false )
                        continue;
                    for ( size_t nextIndex = passIndex + 1; nextIndex < desc._listPass.size(); ++nextIndex )
                    {
                        const RenderGraphPassDesc& next = desc._listPass[nextIndex];
                        next.collectOpenedAttachments( listNextAttachment );
                        const bool bUsesAnyAttachment = VectorUtil::findIf( listNextAttachment, [&listAttachment]( const hashed_string& name )
                        { return VectorUtil::contains( listAttachment, name ); } ) != nullptr;
                        if ( bUsesAnyAttachment == false )
                            continue;
                        const bool bSameRenderPass = canShareRenderPass( next ) && listNextAttachment == listAttachment && usesAnyAttachmentAsTexture( next, listAttachment ) == false;
                        pass._bSuspendRenderPass   = bSameRenderPass ? SW_TRUE : SW_FALSE;
                        break;
                    }
                }
            }

            /**
             * @brief 엔진 코드가 XML 선언 없이 이름으로 읽는 첨부의 역할이면 true 입니다. 그래프 뒤에 내용이 필요하다(언리얼 RDG `QueueTextureExtraction` 의 상시 추출).
             * @details 장면 깊이는 다음 프레임의 깊이 기록 · HZB · 입자 충돌이 읽고, 그림자 맵은 그림자 캐시가 층을 복원할 때 읽는다(`FramePassExecutor`, `ShadowCache`).
             *          프레임마다 달라지는 개발 읽기(gpu.show · NaN 감시 · 장면 캡처)는 실행이 본다(`FrameGraphExecutor::isAttachmentExtracted`).
             */
            static bool isEngineExtractedRole( EngineTextureRole role )
            {
                return role == EngineTextureRole::SceneDepth || role == EngineTextureRole::ShadowMap || role == EngineTextureRole::LocalShadowMap;
            }

            /**
             * @brief 읽는 쪽이 없는 첨부의 마지막 쓰기를 버리게 정합니다(`RenderGraphPassDesc::_listDiscardedAttachment`, `RenderPassAttachment::_bRenderPassLocal`). 묶음(`resolveRenderPassGroups`)을 본다.
             * @details 버리는 첨부: 다른 패스의 텍스처 입력 · 기록 · 지난 프레임 잇기(`Load`) · RW(컴퓨트) · 엔진 읽기가 없다. 마지막으로 여는 래스터 패스 하나만 DontCare 로 닫고 앞 패스는 저장한다 —
             *          기록 차례 · 뷰마다 빠지는 패스 때문에 묶음이 끊기면 뒤 패스가 앞 내용을 불러야 한다. 여는 패스가 모두 이어 그리는 사슬이면 한 렌더 패스 안에서만 사는 첨부다.
             *          XML 이 DontCare 를 적은 첨부는 검증(3-8)이 이미 막았고 여는 패스마다 DontCare 라 여기서 다루지 않는다.
             */
            static void resolveDiscardedAttachments( RenderPipelineDesc& desc )
            {
                for ( RenderGraphPassDesc& pass : desc._listPass )
                {
                    pass._listDiscardedAttachment.clear();
                }
                vector<size_t> listOpener;
                for ( RenderPassAttachment& attachment : desc._listAttachment )
                {
                    attachment._bRenderPassLocal = SW_FALSE;
                    const hashed_string& name    = attachment._name;
                    // 엔진은 멀티샘플 첨부를 읽지 않는다(이름도 다르다, 1-1) — 멀티샘플 깊이는 마지막 장면 패스 뒤에 버린다.
                    const bool bExtracted = attachment.isMultisample() == false && isEngineExtractedRole( attachment._resolvedRole );
                    const bool bKept      = attachment.hasHistory() || attachment._storeOp == RHIRenderPassStoreOp::DontCare || attachment.getOps().usesPreviousFrameContent() ||
                                            bExtracted || RenderGraphPassDesc::isUnorderedAccessAttachment( desc._listPass, name, true ) ||
                                            RenderGraphPassDesc::isUnorderedAccessAttachment( desc._listPass, name, false );
                    if ( bKept )
                        continue;
                    listOpener.clear();
                    bool bRead = false;
                    for ( size_t passIndex = 0; passIndex < desc._listPass.size() && bRead == false; ++passIndex )
                    {
                        const RenderGraphPassDesc& pass = desc._listPass[passIndex];
                        if ( pass.usesAttachmentAsTarget( name ) )
                        {
                            listOpener.push_back( passIndex );
                        }
                        else
                        {
                            bRead = ContainerUtil::containsIf( pass._listResolvedInput, [&name]( const RenderGraphPassDesc::ResolvedAttachment& input )
                            { return input._attachment == name; } );
                        }
                    }
                    const bool bNoOpener = bRead || listOpener.empty();
                    if ( bNoOpener || canShareRenderPass( desc._listPass[listOpener.back()] ) == false )
                        continue;
                    desc._listPass[listOpener.back()]._listDiscardedAttachment.push_back( name );
                    // 후처리 머티리얼은 사슬 사이에 자기 타깃을 복사한다 — 메모리 없는 텍스처는 복사 원본이 될 수 없다(Vulkan TRANSIENT_ATTACHMENT 는 첨부 용도만 받는다,
                    // https://registry.khronos.org/vulkan/specs/latest/man/html/VkImageCreateInfo.html).
                    bool bChained = true;
                    for ( size_t openerIndex = 0; openerIndex < listOpener.size() && bChained; ++openerIndex )
                    {
                        const RenderGraphPassDesc& opener = desc._listPass[listOpener[openerIndex]];
                        const bool                 bLast  = openerIndex + 1 == listOpener.size();
                        bChained                          = canShareRenderPass( opener ) && RenderPassTypeInfo::find( opener._type ).hasRule( RenderPassRule::BlendableLocation ) == false && ( bLast || opener._bSuspendRenderPass != SW_FALSE );
                    }
                    attachment._bRenderPassLocal = bChained ? SW_TRUE : SW_FALSE;
                }
            }

            /** @brief 서식 @p format 의 자리에 @p pName 을 넣은 이름을 intern 합니다. 실행이 프레임마다 이 열쇠를 쓰므로 로드 때 한 번 짓는다. */
            static hashed_string makeResolvedName( string_view format, const utf8* pName )
            {
                StringBuilder<constant::buffer::kMax128> builder;
                builder.appendFormat( format, pName );
                return hashed_string( builder.view() );
            }

            /** @brief 첨부가 선언한 역할의 글(`_role`)을 `_resolvedRole` 에 풉니다. 모르는 글은 Invalid 로 두고 검증(`validateAttachments`)이 알린다. */
            static void resolveAttachmentRoles( RenderPipelineDesc& desc )
            {
                for ( RenderPassAttachment& attachment : desc._listAttachment )
                {
                    if ( RenderPassInputSignature::tryParseAttachmentRole( attachment._role, attachment._resolvedRole ) == false )
                        attachment._resolvedRole = EngineTextureRole::Invalid;
                }
            }

            /**
             * @brief 반투명 색 패스(`usesTranslucentColor`)에 안개 패스의 froxel 볼륨 · 공중 원근 입력을 이어 붙입니다.
             * @details 반투명은 깊이를 쓰지 않아 안개 패스가 그 거리를 모른다 — 표면 셰이더가 같은 입력으로 안개를 입는다(sky/scene_fog.hlsli). 파이프라인은 안개 패스 한 곳에만 적는다.
             *          첨부 역할은 `resolveAttachmentRoles` 가 먼저 푼다. 그래프 접근 · 검사가 `_listInput` 을 보므로 해석 전에 붙인다.
             */
            static void inheritFogInputs( RenderPipelineDesc& desc, const RenderGraphPassDesc& fogPass )
            {
                for ( const hashed_string& name : fogPass._listInput )
                {
                    const RenderPassAttachment* const pAttachment = desc.findAttachment( name );
                    if ( pAttachment == nullptr )
                        continue; // 선언 검사가 안개 패스에서 알린다
                    const EngineTextureRole role      = pAttachment->_resolvedRole;
                    const bool              bFogInput = role == EngineTextureRole::FogVolume || role == EngineTextureRole::SkyAerialPerspective;
                    if ( bFogInput == false )
                        continue;
                    for ( RenderGraphPassDesc& pass : desc._listPass )
                    {
                        if ( RenderPassTypeInfo::find( pass._type ).usesTranslucentColor() && VectorUtil::contains( pass._listInput, name ) == false )
                            pass._listInput.push_back( name );
                    }
                }
            }

            /** @brief 패스의 칸과 블렌드 선언을 PSO 값(`_resolvedRenderState`)으로 합칩니다. 받아 줄 수 없는 선언은 검증(`validatePassBlend`)이 알린다. */
            static void resolvePassRenderState( RenderGraphPassDesc& pass )
            {
                pass._resolvedRenderState                                   = RenderState{};
                static_cast<FixedRenderState&>( pass._resolvedRenderState ) = static_cast<const FixedRenderState&>( pass );
                const RenderBlendPreset* const pPreset                      = pass._blendPreset.empty() ? nullptr : RenderBlendPresetTable::find( pass._blendPreset );
                if ( pPreset != nullptr )
                    pass._resolvedRenderState.setAllBlendTargets( *pPreset );
                const size_t targetCount = pass._listBlendTarget.size();
                for ( size_t targetIndex = 0; targetIndex < targetCount && targetIndex < kMaxColorAttachments; ++targetIndex )
                {
                    pass._resolvedRenderState._arrBlendTarget[targetIndex] = pass._listBlendTarget[targetIndex];
                }
                if ( targetCount == 1 )
                    pass._resolvedRenderState.setAllBlendTargets( pass._listBlendTarget[0] );
                // 반투명의 기록 칸(속도 · 반응 마스크)은 프리셋과 무관하게 미리 곱한 알파다 — 셰이더가 덮을지와 덮임을 알파로 낸다(binding_output.hlsli TranslucentHistory).
                if ( RenderPassTypeInfo::find( pass._type ).writesTranslucentHistory() )
                {
                    for ( uint32 targetIndex = 1; targetIndex < kMaxColorAttachments; ++targetIndex )
                    {
                        pass._resolvedRenderState._arrBlendTarget[targetIndex] = BlendTargetState::makePremultipliedAlpha();
                    }
                }
            }

            /** @brief 패스 하나의 타입 · 뎁스 · 입출력 역할을 해석해 `_resolved*` 에 채웁니다. 역할은 패스의 `_listInputRole`, 없으면 첨부가 선언한 역할(`_resolvedRole`)이다. */
            static void resolvePass( const RenderPipelineDesc& desc, RenderGraphPassDesc& pass )
            {
                // 머티리얼 거르기 — 서술이 적은 칸이 표의 기본값을 덮는다(유니티 LightMode 태그를 렌더러 쪽에서 고르는 자리)
                pass._resolvedMaterialFilter = RenderPassTypeInfo::find( pass._type ).getDefaultMaterialFilter();
                if ( pass._requiredMaterialDefine.empty() == false )
                    pass._resolvedMaterialFilter._requiredDefine = pass._requiredMaterialDefine;
                if ( pass._excludedMaterialDefine.empty() == false )
                    pass._resolvedMaterialFilter._excludedDefine = pass._excludedMaterialDefine;
                const RenderPassAttachment* pDepth = pass._depthAttachment.empty() ? nullptr : desc.findAttachment( pass._depthAttachment );
                pass._resolvedDepthRole            = pDepth != nullptr ? pDepth->_resolvedRole : EngineTextureRole::Invalid;
                pass._resolvedDepthIndex           = pass._depthAttachment.empty() ? optional<uint32>{} : desc.findAttachmentIndex( pass._depthAttachment );
                pass._listResolvedInput.clear();
                pass._listResolvedColorOutput.clear();
                pass._listResolvedOutputIndex.clear();
                auto resolveAttachment = [&desc]( const hashed_string& attachmentName, string_view passRole ) -> RenderGraphPassDesc::ResolvedAttachment
                {
                    const RenderPassAttachment*             pAttachment = desc.findAttachment( attachmentName );
                    RenderGraphPassDesc::ResolvedAttachment resolved{};
                    resolved._attachment    = attachmentName;
                    resolved._declaredIndex = desc.findAttachmentIndex( attachmentName );
                    // 패스가 적은 역할이 첨부 선언을 덮는다. 모르는 글은 Invalid 로 두고 검증(`validatePassInputRoles`)이 알린다.
                    if ( passRole.empty() == false )
                        (void)RenderPassInputSignature::tryParseAttachmentRole( passRole, resolved._role ); // 실패하면 쓰지 않는다
                    else if ( pAttachment != nullptr )
                        resolved._role = pAttachment->_resolvedRole;
                    if ( pAttachment != nullptr && pAttachment->hasHistory() )
                    {
                        resolved._historyBlend    = pAttachment->_history;
                        resolved._historyResource = makeResolvedName( "%#History", attachmentName.c_str() ); // 기록의 그래프 자원 이름
                    }
                    return resolved;
                };
                for ( const hashed_string& inputName : pass._listInput )
                {
                    const RenderPassInputRoleOverride* pOverride = VectorUtil::findBy<&RenderPassInputRoleOverride::_input>( pass._listInputRole, inputName );
                    pass._listResolvedInput.push_back( resolveAttachment( inputName, pOverride != nullptr ? string_view( pOverride->_role ) : string_view{} ) );
                }
                for ( const hashed_string& outputName : pass._listOutput )
                {
                    const RenderPassAttachment* pOutput = desc.findAttachment( outputName );
                    if ( pOutput == nullptr )
                        continue;
                    pass._listResolvedOutputIndex.push_back( static_cast<uint32>( pOutput - desc._listAttachment.data() ) );
                    if ( pOutput->isDepth() == false )
                        pass._listResolvedColorOutput.push_back( resolveAttachment( outputName, string_view{} ) );
                }
                if ( RenderPassTypeInfo::find( pass._type ).usesNamedInputs() )
                {
                    // PassCB 칸 이름 `g_<첨부>Index` · `g_<첨부>HistoryIndex` — 실행이 프레임마다 그 칸에 번호를 적는다
                    for ( RenderGraphPassDesc::ResolvedAttachment& resolvedInput : pass._listResolvedInput )
                    {
                        resolvedInput._indexConstant = makeResolvedName( "g_%#Index", resolvedInput._attachment.c_str() );
                    }
                    for ( RenderGraphPassDesc::ResolvedAttachment& resolvedOutput : pass._listResolvedColorOutput )
                    {
                        if ( resolvedOutput._historyResource.empty() == false )
                            resolvedOutput._indexConstant = makeResolvedName( "g_%#Index", resolvedOutput._historyResource.c_str() );
                    }
                }
                for ( RenderPassValue& value : pass._listValue )
                {
                    value._resolvedConstant = makeResolvedName( "g_%#", value._name.c_str() );
                    value._resolvedValue    = value._space == RenderPassValueSpace::SRGB ? Color::decodeSRGB( value._value ) : value._value;
                }
                // 기록 칸은 서술이 적은 역할이 표의 기본값을 덮는다. 모르는 글은 Invalid 로 두고 검증(`validateAttachmentHistories`)이 알린다.
                EngineTextureRole historyRole = RenderPassTypeInfo::find( pass._type ).getDefaultHistoryRole();
                if ( pass._historyRole.empty() == false && RenderPassInputSignature::tryParseAttachmentRole( pass._historyRole, historyRole ) == false )
                    historyRole = EngineTextureRole::Invalid;
                pass._resolvedHistoryRole = historyRole;
            }
        };

        /** @brief 공유 캐시의 로더입니다 — 에셋 id 로 읽고 검증한다(`RenderPipelineAsset::load`). */
        bool loadPipelineAsset( const AssetID& assetID, RenderPipelineAsset& outAsset )
        {
            return outAsset.load( assetID, SerializeFormat::XML );
        }
    } // namespace

    bool RenderPipelineAsset::supportsFeature( RenderPipelineFeature feature ) const
    {
        for ( const utf8* const pType : EnumNameCache::getEnumData<RenderPipelineFeaturePasses>( feature )._arrPass )
        {
            if ( pType != nullptr && hasPass( hashed_string{ pType } ) == false )
                return false;
        }
        return true;
    }

    bool RenderPipelineAsset::supportsViewMode( RenderViewMode viewMode ) const
    {
        const RenderViewModeInfo& info = RenderViewModeInfo::find( viewMode );
        if ( info._requiredPass == RenderViewModePass::Any )
            return true;
        // 화면 버퍼가 읽는 첨부 역할이다. 걸리지 않은 가림 · 속도는 흰색 · 회색으로 나와 Lit 과 구별되지 않는다. 보기 모드 표가 셰이더 칸 헤더를 끌지 않게 역할은 여기서 정한다.
        EngineTextureRole requiredInput = EngineTextureRole::Invalid;
        switch ( info._screenBuffer )
        {
            case RenderViewScreenBuffer::AmbientOcclusion:
                requiredInput = EngineTextureRole::AmbientOcclusion;
                break;
            case RenderViewScreenBuffer::Velocity:
                requiredInput = EngineTextureRole::Velocity;
                break;
            case RenderViewScreenBuffer::None:
            case RenderViewScreenBuffer::PreTonemapHDRColor:
            case RenderViewScreenBuffer::ExposureFalseColor:
                break;
        }
        return ContainerUtil::containsIf( _desc._listPass, [&info, requiredInput]( const RenderGraphPassDesc& pass )
        {
            const bool bPass = info._requiredPass == RenderViewModePass::Tonemap ? pass.usesTonemap() : pass.supportsScreenBufferView();
            return bPass && ( requiredInput == EngineTextureRole::Invalid || pass.findInputByRole( requiredInput ) != nullptr );
        } );
    }

    const RenderGraphPassDesc* RenderPipelineAsset::findSlotPass( const PassSlot& slot, const utf8* pWhat ) const
    {
        if ( slot._count > 1 )
        {
            SW_LOG_ERROR_ONCE_ID( "RenderPipelineAsset.UniquePassSlotDeclaredTwice", "%# passes are the %# (the first is '%#') - a single-pass lookup gets none", slot._count, pWhat, _desc._listPass[slot._firstIndex]._name );
            return nullptr;
        }
        return slot._count == 1 ? &_desc._listPass[slot._firstIndex] : nullptr;
    }

    const RenderGraphPassDesc* RenderPipelineAsset::findUniquePass( RenderPassTypeKey type ) const
    {
        const RenderPassTypeInfo& info = RenderPassTypeInfo::find( type );
        if ( info.isRepeatableViewPass() )
        {
            SW_LOG_ERROR_ONCE_ID( "RenderPipelineAsset.UniquePassRepeatableType", "Pass type %# repeats in a pipeline - there is no single pass of it (pick the pass by its description)", info.getName() );
            return nullptr;
        }
        return findSlotPass( PassLookup::getTypeSlot( _lookup._listTypeSlot, info ), "pass of one type" );
    }

    const RenderGraphPassDesc* RenderPipelineAsset::findReplacedPass( const RenderPassTypeInfo& slotInfo ) const
    {
        const hashed_string sourceType = slotInfo.getTargetSourceType();
        return sourceType.empty() ? nullptr : findUniquePass( sourceType );
    }

    const RenderGraphPassDesc* RenderPipelineAsset::findShadowPassByDepthRole( EngineTextureRole depthRole ) const
    {
        const size_t roleIndex = static_cast<size_t>( depthRole );
        return roleIndex < static_cast<size_t>( EngineTextureRole::Count ) ? findSlotPass( _lookup._arrShadowDepthRoleSlot[roleIndex], "shadow pass of one depth role" ) : nullptr;
    }

    const RenderGraphPassDesc* RenderPipelineAsset::findPostProcessMaterialPass( PostProcessBlendableLocation location ) const
    {
        return location < PostProcessBlendableLocation::Count ? findSlotPass( _lookup._arrBlendableSlot[location], "post process material pass at one location" ) : nullptr;
    }

    const RenderGraphPassDesc* RenderPipelineAsset::findTonemapPass() const
    {
        return findSlotPass( _lookup._tonemapSlot, "tonemapping pass" );
    }

    const RenderGraphPassDesc* RenderPipelineAsset::findTemporalJitterPass() const
    {
        return findSlotPass( _lookup._temporalJitterSlot, "temporal jitter pass" );
    }

    const RenderGraphPassDesc* RenderPipelineAsset::findDeferredTilePass() const
    {
        return findSlotPass( _lookup._deferredTileSlot, "deferred tile lighting pass" );
    }

    size_t RenderPipelineAsset::findPostProcessStart() const
    {
        const size_t passCount  = _desc._listPass.size();
        size_t       startIndex = passCount;
        for ( size_t passIndex = 0; passIndex < passCount; ++passIndex )
        {
            const RenderPassTypeInfo& info         = RenderPassTypeInfo::find( _desc._listPass[passIndex]._type );
            const bool                bPostProcess = info.shouldSkipWithoutPostProcess() || info.isOutputPass();
            if ( info.shouldDrawSceneMeshes() )
                startIndex = passCount; // 장면이 아직 그려지는 중이다 — 앞에서 찾은 효과(SSAO)는 조명의 입력이었다
            else if ( startIndex == passCount && bPostProcess )
                startIndex = passIndex;
        }
        return startIndex;
    }

    vector<RenderGraphResourceAccess> RenderPipelineAsset::makeFramePassAccesses( const RenderGraphPassDesc& pass ) const
    {
        // 규칙은 여기 한 곳이다 — 입력은 읽기(SRV), 출력은 버퍼면 UAV · 텍스처면 렌더 타깃(깊이 히스토리 복사 같은 그리기), 규칙 밖은 세 목록(언리얼 RDG 패스 파라미터의 접근 하나).
        vector<RenderGraphResourceAccess> listAccess;
        listAccess.reserve( pass._listInput.size() + pass._listOutput.size() + pass._listIndirectArgument.size() + pass._listCopySource.size() + pass._listCopyDestination.size() );
        const auto appendOne = [this, &listAccess]( const hashed_string& name, RenderGraphAccess bufferAccess, RenderGraphAccess textureAccess )
        {
            // 로드 검증이 선언한 자원만 받고 같은 이름 자원을 거절한다 — 여기 닿는 이름은 늘 하나를 찾는다
            const RenderGraphResourceDesc* const pResource = VectorUtil::findBy<&RenderGraphResourceDesc::_name>( _desc._listResource, name );
            const RHIViewableType                viewable  = pResource != nullptr ? pResource->_viewable : RHIViewableType::Buffer;
            const RenderGraphAccess              access    = viewable == RHIViewableType::Texture ? textureAccess : bufferAccess;
            listAccess.push_back( RenderGraphResourceAccess{ name, access, viewable } );
        };
        const auto appendNames = [&appendOne]( const vector<hashed_string>& listName, RenderGraphAccess bufferAccess, RenderGraphAccess textureAccess )
        {
            for ( const hashed_string& name : listName )
            {
                appendOne( name, bufferAccess, textureAccess );
            }
        };
        // 컴퓨트 종류의 텍스처 입력은 RW 텍스처로 읽는다(에뮬 백엔드의 컴퓨트는 샘플 텍스처를 읽지 못한다. 깊이 히스토리를 읽는 HZB 짓기 · GPU 입자). UAV 읽기다.
        const RenderGraphAccess textureInputAccess = RenderPassTypeInfo::find( pass._type ).isComputePass() ? RenderGraphAccess::UnorderedAccessRead : RenderGraphAccess::ShaderRead;
        appendNames( pass._listInput, RenderGraphAccess::ShaderRead, textureInputAccess );
        appendNames( pass._listOutput, RenderGraphAccess::UnorderedAccess, RenderGraphAccess::RenderTarget );
        appendNames( pass._listIndirectArgument, RenderGraphAccess::IndirectArgs, RenderGraphAccess::IndirectArgs );
        appendNames( pass._listCopySource, RenderGraphAccess::CopySource, RenderGraphAccess::CopySource );
        appendNames( pass._listCopyDestination, RenderGraphAccess::CopyDestination, RenderGraphAccess::CopyDestination );
        return listAccess;
    }

    bool RenderPipelineAsset::mergeRenderPassRefs( string_view sourcePath )
    {
        // 묶음의 원소가 앞, 이 파이프라인의 원소가 뒤다 — 세 목록이 같은 규칙이다. 이름이 겹치면 덮어쓰지 않고 검증이 알린다.
        vector<RenderPassAttachment>    listAttachment;
        vector<RenderGraphResourceDesc> listResource;
        vector<RenderGraphPassDesc>     listFramePass;
        for ( const DataPath& passRef : _desc._listRenderFeatureRef )
        {
            RenderFeatureDesc refDesc;
            if ( ReflectedXMLFile::loadDesc( AssetID{ passRef.get() }, refDesc ) == false )
            {
                SW_LOG_ERROR_ID( "RenderPipelineAsset.RenderPassRefNotLoaded", "[%#] render pass '%#' could not be loaded", sourcePath, passRef.get() );
                return false;
            }
            listAttachment.insert( listAttachment.end(), std::make_move_iterator( refDesc._listAttachment.begin() ), std::make_move_iterator( refDesc._listAttachment.end() ) );
            listResource.insert( listResource.end(), std::make_move_iterator( refDesc._listResource.begin() ), std::make_move_iterator( refDesc._listResource.end() ) );
            listFramePass.insert( listFramePass.end(), std::make_move_iterator( refDesc._listFramePass.begin() ), std::make_move_iterator( refDesc._listFramePass.end() ) );
        }
        listAttachment.insert( listAttachment.end(), std::make_move_iterator( _desc._listAttachment.begin() ), std::make_move_iterator( _desc._listAttachment.end() ) );
        listResource.insert( listResource.end(), std::make_move_iterator( _desc._listResource.begin() ), std::make_move_iterator( _desc._listResource.end() ) );
        listFramePass.insert( listFramePass.end(), std::make_move_iterator( _desc._listFramePass.begin() ), std::make_move_iterator( _desc._listFramePass.end() ) );
        _desc._listAttachment = std::move( listAttachment );
        _desc._listResource   = std::move( listResource );
        _desc._listFramePass  = std::move( listFramePass );
        return true;
    }

    uint32 RenderPipelineAsset::validate( string_view sourcePath )
    {
        using Internal = RenderPipelineAssetInternal;
        // 모르는 종류 이름이 있으면 여기서 끝낸다 — 아래 해석 · 규칙은 종류의 줄을 읽는다.
        const uint32 unknownTypeCount = validatePassTypesKnown( sourcePath );
        if ( unknownTypeCount > 0 )
            return unknownTypeCount;
        // 종류 조회 표를 먼저 짓는다 — 선언 규칙이 종류로 묻는다(`validateShadingModel` · `validatePassTypesUnique`). 패스 목록 · 종류 · 퍼뮤테이션은 아래 해석이 바꾸지 않는다.
        rebuildPassSlots();
        Internal::resolveAttachmentRoles( _desc );
        const RenderGraphPassDesc* const pFogPass = findUniquePass( "Fog" );
        if ( pFogPass != nullptr )
            Internal::inheritFogInputs( _desc, *pFogPass );
        uint32 issueCount = validateDeclarations( sourcePath );
        for ( RenderGraphPassDesc& pass : _desc._listPass )
        {
            Internal::resolvePass( _desc, pass );
            Internal::resolvePassRenderState( pass );
        }
        rebuildPassSlots(); // 깊이 역할 칸이 해석 값(`_resolvedDepthRole`)을 본다 — 해석 뒤에 다시 짓는다
        issueCount += validateResolvedPasses( sourcePath );
        Internal::resolvePassSelection( _desc );        // 해석한 첨부 · 입력을 본다
        Internal::resolveRenderPassGroups( _desc );     // 해석한 첨부 · 입력을 본다
        Internal::resolveDiscardedAttachments( _desc ); // 묶음을 본다
        // 그래프 컴파일은 서술이 맞을 때만 본다 — 앞 규칙이 알린 결함(없는 첨부 · 겹친 이름)이 그래프 오류로 한 번 더 나오지 않게.
        if ( issueCount == 0 )
            issueCount += validateGraphsCompile( sourcePath );
        if ( issueCount > 0 )
        {
            SW_LOG_ERROR_ID( "RenderPipelineAsset.PipelineValidationFoundIssues", "[%#] Pipeline validation found %# issues - the render result may be wrong or the GPU may die",
                             sourcePath, issueCount );
        }
        return issueCount;
    }

    RenderPassCapability RenderPipelineAsset::findUnsupportedCapabilities( const RHICapabilities& caps ) const
    {
        const uint32 supportedBits = static_cast<uint32>( RenderGraphPassDesc::computeSupportedCapabilities( caps ) );
        return static_cast<RenderPassCapability>( static_cast<uint32>( _desc._requiredCapabilities ) & ~supportedBits );
    }

    SW_SHARED_ASSET_CACHE( RenderPipeline, RenderPipelineAsset, RenderPipelineAsset::kAssetType.withLoader( AssetTypeLoader::with<RenderPipelineAsset, &loadPipelineAsset>( MemoryTag::RenderCPU ) ) );
} // namespace sw

#include "RenderPipelineAsset.cpp.gen.inl"
