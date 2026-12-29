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
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Material/RenderBlendPreset.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"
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
        _desc   = std::move( staged._desc );
        _lookup = staged._lookup;
    }

    void RenderPipelineAsset::replaceDesc( RenderPipelineDesc desc )
    {
        _desc = std::move( desc );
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
        // 검증 오류가 하나라도 있으면 로드 실패다. 선언하지 않은 첨부 · 모르는 패스 타입이 렌더러까지 가면 렌더러가 코드의 이름 · 포맷으로 짐작해야 한다.
        const uint32 issueCount = validate( sourcePath );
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
        /** @brief 기능 하나가 요구하는 뷰 패스 종류의 이름입니다. 모두 있어야 그 기능이 돈다. 앞에서부터 채우고 남은 칸은 nullptr 다(개수를 따로 적지 않는다). */
        struct RenderPipelineFeaturePasses
        {
            static constexpr uint32 kMaxPassCount = 3;
            const utf8*             _arrPass[kMaxPassCount];
        };

        // 줄은 열거자와 같은 목록(`SW_RENDER_PIPELINE_FEATURE_LIST`, `PackEngineSettings.h`)에서 나온다. 패스 이름이 `kMaxPassCount` 를 넘으면 컴파일 오류다.
        // clang-format off
#define SW_RENDER_PIPELINE_FEATURE_PASS_ROW( id, ... ) { RenderPipelineFeature::id, { { __VA_ARGS__ } } },
        constexpr auto kFeaturePassTable = EnumArray<RenderPipelineFeature, RenderPipelineFeaturePasses>::makeKeyed( { SW_RENDER_PIPELINE_FEATURE_LIST( SW_RENDER_PIPELINE_FEATURE_PASS_ROW ) } );
#undef SW_RENDER_PIPELINE_FEATURE_PASS_ROW
        // clang-format on

        /**
         * @brief 파이프라인 검증 규칙들입니다. 규칙마다 찾은 문제를 오류 로그로 남기고 그 수를 돌려줍니다.
         * @details `RenderPipelineAsset::validate` 가 순서대로 부르고 합을 냅니다. 패스의 해석 값(`_resolved*`)은 `resolveAndValidatePassAttachments` 가
         *          채우고, 그 뒤 규칙들이 그 값을 읽습니다 — 실행도 같은 해석을 쓴다.
         */
        struct RenderPipelineAssetInternal
        {
            /** @brief @p isListed 가 받는 이름을 ", " 로 잇습니다. 오류 글의 "받는 값" 목록을 손으로 적지 않고 표에서 지어 표와 어긋나지 않게 한다. */
            template <typename TEnum, typename TPredicate, typename TName>
            static string joinNames( uint32 count, TPredicate isListed, TName getName )
            {
                string text;
                for ( uint32 index = 0; index < count; ++index )
                {
                    const TEnum value = static_cast<TEnum>( index );
                    if ( isListed( value ) == false )
                        continue;
                    if ( text.empty() == false )
                        text += ", ";
                    text += getName( value );
                }
                return text;
            }

            /** @brief @p isListed 가 받는 패스 종류의 이름 목록입니다. */
            template <typename TPredicate>
            static string joinPassTypeNames( TPredicate isListed )
            {
                const vector<RenderPassTypeInfo>& listType = RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType;
                return joinNames<uint32>( static_cast<uint32>( listType.size() ), [&isListed, &listType]( uint32 typeIndex )
                { return isListed( listType[typeIndex] ); },
                                          [&listType]( uint32 typeIndex )
                { return listType[typeIndex].getName(); } );
            }

            /**
             * @brief 0) 패스가 적은 종류 이름이 종류 표에 있는가. 없는 이름이 하나라도 있으면 `validate` 가 뒤 규칙을 돌리지 않는다 — 뒤 규칙은 종류의 줄을 읽고 `RenderPassTypeInfo::find` 는 모르는 이름에서 멈춘다.
             * @details 종류가 열거였을 때는 XML 읽기가 모르는 철자를 거절했다. 이름이 된 뒤로는 이 규칙이 그 자리다. 빈 이름은 Invalid 줄이라 여기서 지나가고 범위 규칙(2-1)이 거절한다.
             */
            static uint32 validatePassTypesKnown( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const vector<RenderGraphPassDesc>* pListPass : { &desc._listPass, &desc._listFramePass } )
                {
                    for ( const RenderGraphPassDesc& pass : *pListPass )
                    {
                        if ( RenderPassTypeInfo::tryGet( pass._type ) != nullptr )
                            continue;
                        const string listType = joinPassTypeNames( []( const RenderPassTypeInfo& info )
                        { return info.isPipelinePass(); } );
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassTypeUnknown", "[%#] 패스 '%#': 종류 '%#' 은 패스 종류 표에 없는 이름이다 - 받는 이름: %#", sourcePath, pass._name, pass._type, listType );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /** @brief @p index 번째 원소의 열쇠(`Member`)가 앞 원소에도 있으면 true 입니다. 겹침은 둘째부터 알린다(첫 원소가 열쇠로 찾히는 자리). */
            template <auto Member, typename TVector>
            static bool isRepeatedBy( const TVector& list, size_t index )
            {
                return VectorUtil::findIndexBy<Member>( list, std::invoke( Member, list[index] ) ) != index;
            }

            static bool isDepthAttachment( const RenderPassAttachment* pAttachment )
            {
                return pAttachment != nullptr && RHIFormatInfo::isDepth( pAttachment->_format );
            }

            /**
             * @brief 1-1) 프레임 코드가 이름으로 찾는 첨부(`AttachmentNames` 의 장면 깊이 · G버퍼 알베도)는 이름이 역할 이름과 같아야 한다. 둘 중 하나만 바꾸면 깊이 기록 · HZB · 타일 분류가 오류 없이 빠진다.
             * @details 언리얼 FSceneTextures 처럼 엔진이 쥐는 장면 텍스처는 이름이 고정이다. 그 밖의 첨부(그림자 아틀라스 포함)는 역할로 찾으므로 이름이 자유다.
             *          멀티샘플 첨부는 프레임 코드가 읽을 수 없어 반대로 그 이름을 쓰지 못한다(역할은 같게 적는다 — 그 깊이로 그리는 패스가 장면 패스임은 같다).
             */
            static uint32 validateEngineNamedAttachment( const RenderPassAttachment& attachment, string_view sourcePath )
            {
                static constexpr EngineTextureRole kArrEngineNamedRole[] = { EngineTextureRole::SceneDepth, EngineTextureRole::GBufferAlbedo };
                if ( attachment._resolvedRole == EngineTextureRole::Invalid )
                    return 0; // 모르는 역할은 위에서 알렸다
                for ( const EngineTextureRole role : kArrEngineNamedRole )
                {
                    const utf8* const pRoleName = RenderPassInputSignature::getEngineTextureRoleName( role );
                    const bool        bNamed    = attachment._name == hashed_string( pRoleName );
                    if ( bNamed == ( attachment._resolvedRole == role && attachment.isMultisample() == false ) )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentEngineNameRole", "[%#] 첨부 '%#'(역할 '%#'): 프레임이 %# 첨부를 이름으로 찾는다 - 이름 '%#' 과 _role=\"%#\" 을 함께 적는다(멀티샘플 첨부는 다른 이름을 쓴다)",
                                     sourcePath, attachment._name, attachment._role, pRoleName, pRoleName, pRoleName );
                    return 1;
                }
                return 0;
            }

            /** @brief 1) 첨부: 포맷이 렌더 타깃이 될 수 있는가, 이름이 겹치지 않는가, 나눗수 · 역할 표기가 맞는가. 역할을 `_resolvedRole` 에 푼다(뒤 규칙 · 실행이 읽는다). */
            static uint32 validateAttachments( RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( uint32 attachmentIndex = 0; attachmentIndex < desc._listAttachment.size(); ++attachmentIndex )
                {
                    RenderPassAttachment& attachment = desc._listAttachment[attachmentIndex];
                    // 역할은 선언한 글만 받는다. 이름 · 포맷으로 짐작하면 첨부 이름을 바꿀 때 입력 계약이 말없이 깨진다.
                    if ( RenderPassInputSignature::tryParseAttachmentRole( attachment._role, attachment._resolvedRole ) == false )
                    {
                        attachment._resolvedRole  = EngineTextureRole::Invalid;
                        const string listRoleName = joinNames<EngineTextureRole>( static_cast<uint32>( EngineTextureRole::Count ), &RenderPassInputSignature::isAttachmentRole, &RenderPassInputSignature::getEngineTextureRoleName );
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentUnknownRoleMust", "[%#] attachment '%#': unknown role '%#' - must be one of %#", sourcePath, attachment._name, attachment._role,
                                         listRoleName );
                        ++issueCount;
                    }
                    issueCount += validateEngineNamedAttachment( attachment, sourcePath );
                    if ( RHIFormatInfo::isRenderable( attachment._format ) == false )
                    {
                        // 이름은 맞지만 첨부가 될 수 없는 포맷(Unknown · 블록 압축 · R32G32B32_FLOAT) — 트랜지언트를 만들 때 백엔드가 실패한다.
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentFormatCannotRender", "[%#] attachment '%#': format '%#' cannot be a render target", sourcePath, attachment._name, EnumNameCache::getEnumName( attachment._format ) );
                        ++issueCount;
                    }
                    if ( isRepeatedBy<&RenderPassAttachment::_name>( desc._listAttachment, attachmentIndex ) )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentNameDuplicated", "[%#] attachment '%#' name is duplicated", sourcePath, attachment._name );
                        ++issueCount;
                    }
                    if ( attachment.isFixedSize() )
                    {
                        // 고정 크기는 배율 규칙과 함께 쓰지 않는다 — 어느 쪽이 크기를 정하는지 둘이 되면 렌더 배율이 바뀔 때 PSO · 뷰포트가 갈린다.
                        const bool bBothAxes     = attachment._width != 0 && attachment._height != 0;
                        const bool bScaled       = attachment._resolutionDivisor != 1 || attachment._resolutionSpace != RenderResolutionSpace::Render;
                        const bool bNotFixedPair = bBothAxes == false || bScaled;
                        if ( bNotFixedPair || attachment.isShadowAtlas() )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentFixedSizeInvalid",
                                             "[%#] attachment '%#': _width %# x _height %# - write both, keep _resolutionDivisor 1 and _resolutionSpace Render, and not on a shadow map (its size is the render config's)",
                                             sourcePath, attachment._name, attachment._width, attachment._height );
                            ++issueCount;
                        }
                    }
                    if ( RenderPassAttachment::isSupportedResolutionDivisor( attachment._resolutionDivisor ) == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentResolutionDivisorOnlyAccepted", "[%#] attachment '%#': _resolutionDivisor %# - only powers of two up to %# are accepted", sourcePath,
                                         attachment._name, attachment._resolutionDivisor, kMaxResolutionDivisor );
                        ++issueCount;
                    }
                    // 기록은 셰이더가 읽는 복사본이고 그림자 맵은 셰이더가 읽는다 — 멀티샘플은 읽을 수 없다.
                    const bool bKnownCount = attachment._sampleCount == 1 || attachment._sampleCount == kMultisampleCount;
                    const bool bMustBeRead = attachment.hasHistory() || attachment.isShadowAtlas();
                    const bool bUnreadable = attachment.isMultisample() && bMustBeRead;
                    if ( bKnownCount == false || bUnreadable )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentSampleCountInvalid", "[%#] 첨부 '%#': _sampleCount %# - 1 아니면 %# 이고, 기록(_history) 첨부와 그림자 맵은 1 이어야 한다", sourcePath,
                                         attachment._name, attachment._sampleCount, kMultisampleCount );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /** @brief 셰이딩 방식이 패스 구성과 맞는가. 이름만 Deferred 인 파이프라인을 막는다(모르는 이름은 열거 읽기가 먼저 거절한다). */
            static uint32 validateShadingModel( const RenderPipelineAsset& asset, string_view sourcePath )
            {
                const RenderPipelineDesc& desc                = asset.getDesc();
                const bool                bForward            = desc._shadingModel == RenderPipelineShadingModel::Forward;
                const bool                bDeferred           = desc._shadingModel == RenderPipelineShadingModel::Deferred;
                const bool                bHasGBuffer         = asset.hasPass( "GBuffer" );
                const bool                bHasLighting        = asset.hasPass( "Lighting" );
                const bool                bForwardWithGBuffer = bForward && bHasGBuffer;
                const bool                bDeferredIncomplete = bDeferred && ( bHasGBuffer == false || bHasLighting == false );
                if ( bForwardWithGBuffer || bDeferredIncomplete )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.ShadingModelPassMismatch", "[%#] _shadingModel '%#' does not match its passes - Deferred needs GBuffer and Lighting passes, Forward has no GBuffer pass", sourcePath,
                                     EnumNameCache::getEnumName( desc._shadingModel ) );
                    return 1;
                }
                return 0;
            }

            /** @brief 패스의 칸과 블렌드 선언을 PSO 값(`_resolvedRenderState`)으로 합칩니다. 받아 줄 수 없는 블렌드 선언의 수를 돌려줍니다. */
            static uint32 resolvePassRenderState( RenderGraphPassDesc& pass, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                pass._resolvedRenderState                                   = RenderState{};
                static_cast<FixedRenderState&>( pass._resolvedRenderState ) = static_cast<const FixedRenderState&>( pass );
                if ( pass._blendPreset.empty() == false && pass._listBlendTarget.empty() == false )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassBlendPresetAndTargets", "[%#] pass '%#': _blendPreset and _listBlendTarget go separately - write one of them", sourcePath, pass._name );
                    ++issueCount;
                }
                if ( pass._blendPreset.empty() == false )
                {
                    const RenderBlendPreset* const pPreset = RenderBlendPresetTable::find( pass._blendPreset );
                    if ( pPreset != nullptr )
                    {
                        pass._resolvedRenderState.setAllBlendTargets( *pPreset );
                    }
                    else
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassBlendPresetUnknown", "[%#] pass '%#': _blendPreset '%#' is not in the blend preset table (EngineDefaultAssets _blendPresets)", sourcePath, pass._name, pass._blendPreset );
                        ++issueCount;
                    }
                }
                const size_t targetCount = pass._listBlendTarget.size();
                // 스왑체인 출력은 컬러 출력 목록에 들지 않는다 — 그 패스는 타깃이 하나다.
                const size_t colorCount = VectorUtil::contains( pass._listOutput, RenderGraphPassDesc::getSwapchainOutputName() ) ? 1u : pass._listResolvedColorOutput.size();
                if ( targetCount > 1 && targetCount != colorCount )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassBlendTargetCount", "[%#] pass '%#': %# blend targets for %# color outputs - write one (for all) or one per output", sourcePath, pass._name,
                                     static_cast<uint32>( targetCount ), static_cast<uint32>( colorCount ) );
                    ++issueCount;
                }
                for ( size_t targetIndex = 0; targetIndex < targetCount && targetIndex < kMaxColorAttachments; ++targetIndex )
                {
                    const BlendTargetState& target  = pass._listBlendTarget[targetIndex];
                    const utf8* const       pReason = target.findInvalidReason();
                    if ( pReason != nullptr )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassBlendTargetInvalid", "[%#] pass '%#': blend target %#: %#", sourcePath, pass._name, static_cast<uint32>( targetIndex ), pReason );
                        ++issueCount;
                    }
                    pass._resolvedRenderState._arrBlendTarget[targetIndex] = target;
                }
                if ( targetCount == 1 )
                    pass._resolvedRenderState.setAllBlendTargets( pass._listBlendTarget[0] );
                return issueCount;
            }

            /** @brief 패스가 첨부로 여는 이름입니다 — 컬러 출력(선언 차례) 뒤에 깊이. 렌더 패스 하나의 첨부 집합이다. */
            static void collectOpenedAttachments( const RenderGraphPassDesc& pass, vector<hashed_string>& outListAttachment )
            {
                outListAttachment.clear();
                for ( const hashed_string& output : pass._listOutput )
                {
                    if ( output != pass._depthAttachment )
                        outListAttachment.push_back( output );
                }
                if ( pass._depthAttachment.empty() == false )
                    outListAttachment.push_back( pass._depthAttachment );
            }

            /** @brief 패스가 첨부로 여는 이름(`collectOpenedAttachments` 차례) 가운데 선언된 첨부마다 @p fn 을 부릅니다. 선언하지 않은 이름은 2-1 검사가 알린다. */
            template <typename TFunction>
            static void forEachOpenedAttachment( const RenderPipelineDesc& desc, const RenderGraphPassDesc& pass, TFunction fn )
            {
                vector<hashed_string> listName;
                collectOpenedAttachments( pass, listName );
                for ( const hashed_string& name : listName )
                {
                    const RenderPassAttachment* pAttachment = desc.findAttachment( name );
                    if ( pAttachment != nullptr )
                        fn( *pAttachment );
                }
            }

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
                    const bool bDepthWritten    = pass._resolvedDepthIndex.has_value() == false || isWrittenByAlwaysPass( *pass._resolvedDepthIndex );
                    pass._bDrawsOverEarlierPass = ( bDepthWritten && VectorUtil::allOf( pass._listResolvedOutputIndex, isWrittenByAlwaysPass ) ) ? SW_TRUE : SW_FALSE;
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
                    collectOpenedAttachments( pass, listAttachment );
                    if ( listAttachment.empty() || canShareRenderPass( pass ) == false )
                        continue;
                    for ( size_t nextIndex = passIndex + 1; nextIndex < desc._listPass.size(); ++nextIndex )
                    {
                        const RenderGraphPassDesc& next = desc._listPass[nextIndex];
                        collectOpenedAttachments( next, listNextAttachment );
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
             * @details 장면 깊이는 다음 프레임의 깊이 기록 · HZB · 입자 충돌이 읽고, 그림자 맵은 그림자 캐시가 층을 복원할 때 읽는다(`FramePassRecorder`, `ShadowCache`).
             *          프레임마다 달라지는 개발 읽기(gpu.show · NaN 감시 · 장면 캡처)는 실행이 본다(`FrameRecorder::isAttachmentExtracted`).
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

            /**
             * @brief 3-8) 저장하지 않는 첨부(`_storeOp` DontCare)는 쓰는 패스가 하나이고 읽는 패스가 없어야 한다. 그렇지 않으면 다음 패스가 정의되지 않은 값을 읽는다.
             */
            static uint32 validateAttachmentStoreOps( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderPassAttachment& attachment : desc._listAttachment )
                {
                    if ( attachment._storeOp != RHIRenderPassStoreOp::DontCare )
                        continue;
                    uint32 useCount{ 0 };
                    bool   bRead{ false };
                    for ( const RenderGraphPassDesc& pass : desc._listPass )
                    {
                        bRead = bRead || VectorUtil::contains( pass._listInput, attachment._name );
                        if ( pass.usesAttachmentAsTarget( attachment._name ) )
                            ++useCount;
                    }
                    if ( bRead || useCount > 1 )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentDiscardedButUsed", "[%#] attachment '%#': _storeOp DontCare leaves its contents undefined, but a pass reads it or more than one pass opens it", sourcePath, attachment._name );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 패스의 렌더 상태 조합을 실행이 받아 줄 수 있는가. XML 값이 곧 PSO 값이라, 실행과 어긋나면 무시하지 않고 오류다.
             * @details 깊이 테스트는 그 패스 실행이 깊이를 붙일 때만 켤 수 있고(표의 DepthTest), 깊이를 시험하지 않으면 붙이지 않는다 — 어긋나면 PSO 와 렌더 패스의 깊이 형식이 달라 백엔드 검증 오류가 난다.
             *          풀스크린 삼각형에는 앞뒤 의미가 없어 컬링이 화면을 비운다. 반투명 패스의 블렌드를 끄는 것은 고를 수 있지만 대개 실수라 경고한다.
             */
            static uint32 validatePassRenderState( RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( RenderGraphPassDesc& pass : desc._listPass )
                {
                    const RenderPassTypeInfo& info   = RenderPassTypeInfo::find( pass._type );
                    const bool                bDepth = pass._depthAttachment.empty() == false;
                    issueCount += resolvePassRenderState( pass, sourcePath );
                    if ( info.usesBoxVolume() && pass._cullMode != CullMode::Front )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassBoxVolumeCull", "[%#] pass '%#' draws box volumes - _cullMode must be Front (back faces only), not '%#'", sourcePath, pass._name, EnumNameCache::getEnumName( pass._cullMode ) );
                        ++issueCount;
                    }
                    const bool bFullscreenDraw = info.shouldDrawSceneMeshes() == false && info.usesBoxVolume() == false;
                    if ( bFullscreenDraw && pass._cullMode != CullMode::None )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassFullscreenCull", "[%#] pass '%#' draws a fullscreen triangle - _cullMode must be None, not '%#'", sourcePath, pass._name, EnumNameCache::getEnumName( pass._cullMode ) );
                        ++issueCount;
                    }
                    const bool bNoDepthBinding = bDepth == false || info.usesDepthTest() == false;
                    if ( pass._bEnableDepthTest && bNoDepthBinding )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassDepthTestNoDepth", "[%#] pass '%#': _bEnableDepthTest needs a _depthAttachment and a pass type that binds depth (%#)", sourcePath, pass._name, pass._type );
                        ++issueCount;
                    }
                    if ( pass._bEnableDepthTest == false && bDepth )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassDepthWithoutTest", "[%#] pass '%#' binds _depthAttachment '%#' without _bEnableDepthTest - remove the attachment or turn the test on", sourcePath, pass._name, pass._depthAttachment );
                        ++issueCount;
                    }
                    if ( pass._bEnableDepthWrite && pass._bEnableDepthTest == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassDepthWriteNoTest", "[%#] pass '%#': _bEnableDepthWrite needs _bEnableDepthTest", sourcePath, pass._name );
                        ++issueCount;
                    }
                    // 표가 "XML 은 끌 수만 있다" 고 적은 칸은 켤 수 없다 — 실행이 그 값을 받지 않는다. 깊이를 쓰지 않는 패스(반투명 · 하늘 · 강조)는 장면 깊이를 입력으로 읽거나 테스트만 하는 첨부로 쥔다.
                    else if ( pass._bEnableDepthWrite && info.writesDepth() == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassDepthWriteNotWritable", "[%#] pass '%#': a %# pass does not write depth - set _bEnableDepthWrite=\"false\"", sourcePath, pass._name,
                                         pass._type );
                        ++issueCount;
                    }
                    // 앞면 컬링 종류(인버티드 헐 외곽선 · 강조)는 None 으로만 바꿀 수 있다 — Back 이면 부풀린 껍질의 앞면이 물체를 덮는다.
                    if ( info.usesFrontCulling() && pass._cullMode == CullMode::Back )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassCullFrontType", "[%#] pass '%#': a %# pass culls front faces (inverted hull) - _cullMode must be Front or None, not Back", sourcePath, pass._name,
                                         pass._type );
                        ++issueCount;
                    }
                    // 같은 규칙을 머티리얼을 합친 값에도 건다(`FixedRenderState::findInvalidReason`). 깊이 쓰기는 위가 알렸다.
                    const utf8* const pStateReason = pass._bEnableDepthWrite && pass._bEnableDepthTest == false ? nullptr : pass.findInvalidReason();
                    if ( pStateReason != nullptr )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassRenderStateInvalid", "[%#] pass '%#': %#", sourcePath, pass._name, pStateReason );
                        ++issueCount;
                    }
                    if ( pass._resolvedRenderState.isAnyBlendEnabled() == false && info.getBlend() != RenderPassBlend::None )
                        SW_LOG_WARNING_ID( "RenderPipelineAsset.PassBlendOff", "[%#] pass '%#': blending is off on a %# pass - its colors overwrite the scene", sourcePath, pass._name, pass._type );
                }
                return issueCount;
            }

            /**
             * @brief 프레임 그래프(`_listResource` · `_listFramePass`)가 실행과 맞는가.
             * @details 자원: 이름이 겹치지 않고 첨부와도 겹치지 않으며 종류가 Persistent · External 이다(Transient 는 첨부다).
             *          패스: 타입이 프레임 패스이고 한 번만 나오며(실행이 종류마다 한 번 모든 뷰를 돈다), 입출력이 선언한 자원이고, 이름이 뷰 패스와 겹치지 않는다.
             *          셰이더 · 진입점 · 퍼뮤테이션 · 깊이 첨부 칸은 비어 있어야 한다 — 셰이더는 표(`RenderPassTypeInfo`)의 것이고 쿠커 · 엔진 PSO 가 같은 표를 본다. 적어도 실행이 읽지 않으면 XML 이 거짓말을 한다.
             */
            static uint32 validateFrameGraph( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( size_t resourceIndex = 0; resourceIndex < desc._listResource.size(); ++resourceIndex )
                {
                    const RenderGraphResourceDesc& resource = desc._listResource[resourceIndex];
                    if ( resource._name.empty() )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FrameResourceNoName", "[%#] frame graph: a resource needs a _name", sourcePath );
                        ++issueCount;
                    }
                    if ( resource._type == RenderGraphResourceType::Transient )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FrameResourceTransient", "[%#] frame graph '%#': _type must be Persistent or External - transient images are attachments", sourcePath, resource._name );
                        ++issueCount;
                    }
                    if ( desc.findAttachment( resource._name ) != nullptr )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FrameResourceIsAttachment", "[%#] frame graph '%#': the name is also an attachment", sourcePath, resource._name );
                        ++issueCount;
                    }
                    // 첫 칸을 찾는 자리(`findBy`)가 그 칸을 고르므로 둘째 칸부터 알린다.
                    if ( isRepeatedBy<&RenderGraphResourceDesc::_name>( desc._listResource, resourceIndex ) )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FrameResourceDuplicated", "[%#] frame graph '%#': the resource is declared twice", sourcePath, resource._name );
                        ++issueCount;
                    }
                }
                for ( size_t passIndex = 0; passIndex < desc._listFramePass.size(); ++passIndex )
                {
                    const RenderGraphPassDesc& pass = desc._listFramePass[passIndex];
                    const RenderPassTypeInfo&  info = RenderPassTypeInfo::find( pass._type );
                    if ( info.isFramePass() == false )
                    {
                        const string listFrameType = joinPassTypeNames( []( const RenderPassTypeInfo& typeInfo )
                        { return typeInfo.isFramePass(); } );
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassType", "[%#] frame graph '%#': _type must be a frame pass type (%#)", sourcePath, pass._name, listFrameType );
                        ++issueCount;
                    }
                    const bool bTableOwnsShader = pass._shaderPath.empty() && pass._vertexEntryPoint.empty() && pass._pixelEntryPoint.empty() && pass._computeEntryPoint.empty() &&
                                                  pass._geometryEntryPoint.empty() && pass._hullEntryPoint.empty() && pass._domainEntryPoint.empty() && pass._listPermutation.empty();
                    if ( bTableOwnsShader == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassShader", "[%#] frame graph '%#': a frame pass takes its shader from the pass type table - leave shader, entry point and permutation fields empty", sourcePath,
                                         pass._name );
                        ++issueCount;
                    }
                    const bool bHasViewField = pass._depthAttachment.empty() == false || pass._minPostQuality != 0 || pass._listInputRole.empty() == false;
                    if ( bHasViewField )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassViewField", "[%#] frame graph '%#': _depthAttachment, _minPostQuality and _listInputRole are view pass fields", sourcePath, pass._name );
                        ++issueCount;
                    }
                    // 컴퓨트 큐는 드로우 · 렌더 타깃 상태를 모른다 — 표의 컴퓨트 종류만 비동기 큐에 둘 수 있다(깊이 히스토리는 풀스크린 드로우다).
                    if ( pass._queue == RHIQueueType::AsyncCompute && info.isComputePass() == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassAsyncNotCompute", "[%#] frame graph '%#': _queue AsyncCompute needs a compute pass type - this type draws on the graphics queue", sourcePath, pass._name );
                        ++issueCount;
                    }
                    for ( const hashed_string& name : pass._listInput )
                    {
                        if ( VectorUtil::containsBy<&RenderGraphResourceDesc::_name>( desc._listResource, name ) == false )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassInputNotResource", "[%#] frame graph '%#': input '%#' is not in _listResource", sourcePath, pass._name, name );
                            ++issueCount;
                        }
                    }
                    for ( const hashed_string& name : pass._listOutput )
                    {
                        if ( VectorUtil::containsBy<&RenderGraphResourceDesc::_name>( desc._listResource, name ) == false )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassOutputNotResource", "[%#] frame graph '%#': output '%#' is not in _listResource", sourcePath, pass._name, name );
                            ++issueCount;
                        }
                    }
                    // 규칙 밖 접근(간접 인자 · 복사)도 선언한 자원이고, 간접 인자는 버퍼다.
                    for ( const vector<hashed_string>* pListName : { &pass._listIndirectArgs, &pass._listCopySource, &pass._listCopyDestination } )
                    {
                        for ( const hashed_string& name : *pListName )
                        {
                            const RenderGraphResourceDesc* pResource = VectorUtil::findBy<&RenderGraphResourceDesc::_name>( desc._listResource, name );
                            if ( pResource == nullptr )
                            {
                                SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassAccessNotResource", "[%#] frame graph '%#': indirect-args or copy name '%#' is not in _listResource", sourcePath, pass._name, name );
                                ++issueCount;
                            }
                            else if ( pListName == &pass._listIndirectArgs && pResource->_viewable != RHIViewableType::Buffer )
                            {
                                SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassIndirectArgsNotBuffer", "[%#] frame graph '%#': _listIndirectArgs names a texture - indirect arguments are a buffer", sourcePath, pass._name );
                                ++issueCount;
                            }
                        }
                    }
                    // 한 패스의 한 이름은 접근 하나다 — 둘이면 어느 상태로 둘지 정할 수 없다(그래프의 `Renderer.GraphDuplicateAccess` 와 같은 규칙을 로드에서 먼저 막는다).
                    {
                        vector<hashed_string> listSeen;
                        for ( const vector<hashed_string>* pListName : { &pass._listInput, &pass._listOutput, &pass._listIndirectArgs, &pass._listCopySource, &pass._listCopyDestination } )
                        {
                            for ( const hashed_string& name : *pListName )
                            {
                                if ( VectorUtil::contains( listSeen, name ) )
                                {
                                    SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassDuplicateAccess",
                                                     "[%#] frame graph '%#': resource '%#' is named twice in one frame pass (input, output, indirect args, copy) - one pass has one access per resource", sourcePath, pass._name,
                                                     name );
                                    ++issueCount;
                                }
                                listSeen.push_back( name );
                            }
                        }
                    }
                    // 같은 종류를 두 번 선언하는 검사는 조회 표가 첫 패스를 쥐므로 `validatePassTypesUnique` 가 한다.
                    if ( isRepeatedBy<&RenderGraphPassDesc::_name>( desc._listFramePass, passIndex ) )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassNameDuplicated", "[%#] frame graph '%#': the frame pass is declared twice", sourcePath, pass._name );
                        ++issueCount;
                    }
                    if ( VectorUtil::containsBy<&RenderGraphPassDesc::_name>( desc._listPass, pass._name ) )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassNameIsViewPass", "[%#] frame graph '%#': a view pass has the same name", sourcePath, pass._name );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /** @brief 선택 스테이지 칸과 컴퓨트 패스의 선언이 실행과 맞는가. 컬러 출력 하나, 깊이 형식이 아닌 입력 최대 둘(RW 슬롯 — 에뮬 백엔드의 슬롯이 셋이다), 고른 셰이더, 블렌드 없음. 진입점 칸은 컴퓨트 패스만 쓴다. */
            static uint32 validateComputePasses( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                static constexpr size_t kMaxInputCount = 2;
                uint32                  issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    // 이름 바인딩 · 값은 컴퓨트 패스의 루트 상수, 풀스크린 패스의 PassCB 끝 칸이다 — 다른 패스는 읽는 쪽이 없다.
                    const RenderPassTypeInfo& info             = RenderPassTypeInfo::find( pass._type );
                    const bool                bNamed           = pass._inputBinding == RenderPassInputBinding::Name;
                    const bool                bFullscreen      = info.usesNamedInputs();
                    const bool                bPipelineCompute = info.isPipelineComputePass();
                    const bool                bUsesNamedParams = bNamed || pass._listValue.empty() == false;
                    const bool                bNamedCompute    = bNamed && bFullscreen == false;
                    const bool                bReadsNamed      = bPipelineCompute || bFullscreen;
                    const bool                bOneColorOutput  = pass._listOutput.size() == 1 && pass._listResolvedColorOutput.size() == 1;
                    if ( bUsesNamedParams && bReadsNamed == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassNamedBindingNotCompute", "[%#] pass '%#': _inputBinding Name and _listValue are for a Compute or Fullscreen pass", sourcePath, pass._name );
                        ++issueCount;
                    }
                    if ( bFullscreen )
                    {
                        // 풀스크린 패스는 셰이더가 고른 이름으로만 읽는다 — 역할 바인딩의 입력 계약(종류 표)이 없다.
                        if ( bNamed == false )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassFullscreenNeedsNamedBinding", "[%#] pass '%#': a Fullscreen pass binds by name - set _inputBinding=\"Name\"", sourcePath, pass._name );
                            ++issueCount;
                        }
                        if ( pass._shaderPath.empty() )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassFullscreenNeedsShader", "[%#] pass '%#': a Fullscreen pass needs _shaderPath - there is no default fullscreen shader", sourcePath, pass._name );
                            ++issueCount;
                        }
                        if ( bOneColorOutput == false )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassFullscreenOneOutput", "[%#] pass '%#': a Fullscreen pass writes exactly one color attachment (not Swapchain, not depth)", sourcePath, pass._name );
                            ++issueCount;
                        }
                        if ( pass.countNamedParams() > RenderGraphPassDesc::kMaxNamedPassCBParams )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassFullscreenParamsFull", "[%#] pass '%#': output history, inputs and values do not fit the PassCB user params (kMaxNamedPassCBParams)", sourcePath,
                                             pass._name );
                            ++issueCount;
                        }
                        for ( const hashed_string& inputName : pass._listInput )
                        {
                            if ( VectorUtil::contains( pass._listOutput, inputName ) )
                            {
                                SW_LOG_ERROR_ID( "RenderPipelineAsset.PassFullscreenInputIsOutput", "[%#] pass '%#': a Fullscreen pass cannot read the attachment it writes ('%#') - read its history instead", sourcePath,
                                                 pass._name, inputName );
                                ++issueCount;
                            }
                        }
                    }
                    if ( pass._listValue.empty() == false && bNamed == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassValueNeedsNamedBinding", "[%#] pass '%#': _listValue goes to root constants of a name-bound pass - set _inputBinding=\"Name\"", sourcePath, pass._name );
                        ++issueCount;
                    }
                    for ( size_t valueIndex = 0; valueIndex < pass._listValue.size(); ++valueIndex )
                    {
                        if ( isRepeatedBy<&RenderPassValue::_name>( pass._listValue, valueIndex ) )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassValueDuplicated", "[%#] pass '%#': _listValue name '%#' is written twice", sourcePath, pass._name, pass._listValue[valueIndex]._name );
                            ++issueCount;
                        }
                    }
                    // 루트 상수는 컴퓨트 패스의 칸이다. 풀스크린 패스는 PassCB 끝 칸(위 `kMaxNamedPassCBParams`)이라 이 상한을 걸면 맞는 패스도 거절한다.
                    if ( bNamedCompute && pass.countNamedRootConstants() > shaderslot::kRootConstantDwords )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassNamedRootConstantsFull", "[%#] pass '%#': sizes, output, output history, inputs and values do not fit the root constants (SW_ROOT_DWORD_COUNT)", sourcePath,
                                         pass._name );
                        ++issueCount;
                    }
                    // 기록 · 입력은 머티리얼 칸 띠를 차례로 빌린다(`executeNamedComputePass`(ComputePassExecutor.cpp)). 루트 블록(32)이 띠보다 커서 칸 수만으로는 막지 못한다.
                    if ( bNamedCompute && pass.countNamedParams() - static_cast<uint32>( pass._listValue.size() ) > shaderslot::kMaterialTextureCount )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassNamedTexturesFull", "[%#] pass '%#': output history and inputs do not fit the material texture band (MATERIAL_TEXTURE_COUNT)", sourcePath, pass._name );
                        ++issueCount;
                    }
                    const bool bHasOptionalStage = pass.hasOptionalStage();
                    if ( pass._hullEntryPoint.empty() != pass._domainEntryPoint.empty() )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassHullNeedsDomain", "[%#] pass '%#': _hullEntryPoint and _domainEntryPoint go together", sourcePath, pass._name );
                        ++issueCount;
                    }
                    // 머티리얼 변형은 머티리얼 셰이더의 정점 출력으로 만들어져 패스 셰이더의 스테이지와 신호가 맞지 않는다.
                    const bool bNoOwnShader = bPipelineCompute || info.usesMaterialShader();
                    if ( bHasOptionalStage && bNoOwnShader )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassOptionalStageNotAllowed",
                                         "[%#] pass '%#': geometry, hull and domain stages need a pass that draws with its own shader (not a material shader, not a Compute pass)", sourcePath, pass._name );
                        ++issueCount;
                    }
                    if ( bPipelineCompute == false )
                    {
                        if ( pass._computeEntryPoint.empty() == false )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassComputeEntryOnCompute", "[%#] pass '%#': _computeEntryPoint is only for a Compute pass", sourcePath, pass._name );
                            ++issueCount;
                        }
                        continue;
                    }
                    if ( pass._shaderPath.empty() )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassComputeNeedsShader", "[%#] pass '%#': a Compute pass needs _shaderPath - there is no default compute shader", sourcePath, pass._name );
                        ++issueCount;
                    }
                    if ( bOneColorOutput == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassComputeOneOutput", "[%#] pass '%#': a Compute pass writes exactly one color attachment (not Swapchain, not depth)", sourcePath, pass._name );
                        ++issueCount;
                    }
                    // RW 칸 바인딩만 칸 수(에뮬 백엔드의 RW 칸 셋)와 깊이 형식에 묶인다 — 이름 바인딩은 입력을 셰이더 읽기 번호로 걸어 루트 상수 칸만 센다(위).
                    if ( bNamed == false && pass._listInput.size() > kMaxInputCount )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassComputeTooManyInputs", "[%#] pass '%#': a role-bound Compute pass reads at most two attachments - set _inputBinding=\"Name\" for more", sourcePath, pass._name );
                        ++issueCount;
                    }
                    for ( const hashed_string& inputName : pass._listInput )
                    {
                        if ( bNamed == false && isDepthAttachment( desc.findAttachment( inputName ) ) )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassComputeDepthInput",
                                             "[%#] pass '%#': a role-bound Compute pass cannot bind a depth format as a RW texture ('%#') - read a SceneDepthCopy or set _inputBinding=\"Name\"", sourcePath, pass._name,
                                             inputName );
                            ++issueCount;
                        }
                        if ( VectorUtil::contains( pass._listOutput, inputName ) )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassComputeInputIsOutput", "[%#] pass '%#': a Compute pass cannot read the attachment it writes ('%#')", sourcePath, pass._name, inputName );
                            ++issueCount;
                        }
                    }
                    if ( pass._resolvedRenderState.isAnyBlendEnabled() )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassComputeBlend", "[%#] pass '%#': a Compute pass has no blend state", sourcePath, pass._name );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 패스들이 요구하는 장치 능력이 파이프라인이 밝힌 `_requiredCapabilities` 와 같은가. 능력 비트마다 따로 알린다.
             * @details 빠진 능력은 그 능력이 없는 백엔드에서 패스 하나가 조용히 빠지는 자리다. 남는 능력은 돌 수 있는 백엔드에서 렌더러가 파이프라인을 거절하게 한다.
             */
            static uint32 validateRequiredCapabilities( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                // 능력 목록은 비트 하나씩 돈다 — 능력과 장치 칸 · 패스 칸의 대응은 `RenderGraphPassDesc` 의 능력 표 한 곳이다.
                constexpr uint32 kCapabilityBitCount = sizeof( RenderPassCapability ) * 8;
                const uint32     declaredBits        = static_cast<uint32>( desc._requiredCapabilities );
                uint32           requiredBits        = 0;
                uint32           issueCount          = 0;
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const uint32 passBits = static_cast<uint32>( pass.computeRequiredCapabilities() );
                    requiredBits |= passBits;
                    for ( uint32 bitIndex = 0; bitIndex < kCapabilityBitCount; ++bitIndex )
                    {
                        const uint32 bit = 1u << bitIndex;
                        if ( ( passBits & ~declaredBits & bit ) == 0 )
                            continue;
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassCapabilityNotDeclared",
                                         "[%#] pass '%#' needs the device capability %# - write it in _requiredCapabilities (backends without it do not take this pipeline)", sourcePath, pass._name,
                                         EnumNameCache::getEnumName( static_cast<RenderPassCapability>( bit ) ) );
                        ++issueCount;
                    }
                }
                for ( uint32 bitIndex = 0; bitIndex < kCapabilityBitCount; ++bitIndex )
                {
                    const uint32 bit = 1u << bitIndex;
                    if ( ( declaredBits & ~requiredBits & bit ) == 0 )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.CapabilityDeclaredButUnused", "[%#] _requiredCapabilities has %# but no pass needs it - remove it (backends without it would refuse this pipeline)",
                                     sourcePath, EnumNameCache::getEnumName( static_cast<RenderPassCapability>( bit ) ) );
                    ++issueCount;
                }
                return issueCount;
            }

            /** @brief 2-0) 패스 이름은 하나뿐이어야 한다 — 이름이 패스의 열쇠라 뒤의 것은 버려진다. */
            static uint32 validatePassNamesUnique( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( size_t passIndex = 0; passIndex < desc._listPass.size(); ++passIndex )
                {
                    if ( isRepeatedBy<&RenderGraphPassDesc::_name>( desc._listPass, passIndex ) )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassDeclaredTwiceName", "[%#] pass '%#' is declared twice - the name is the pass key, so the later one is dropped", sourcePath, desc._listPass[passIndex]._name );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 2-0d) 시간 누적 패스(기록 칸 `_historyRole` 이나 지터 `_bTemporalJitter` 를 가진 패스)의 첫 출력은 기록(`_history`)을 적어야 하고, 기록 첨부는 쓰는 패스가 하나다.
             *        Adaptive 기록은 지터 패스가 쓴다.
             *        기록은 그 패스가 끝에 출력을 복사한 것이다.
             * @details 기록 · 기록 칸 · 지터는 패스 종류가 아니라 서술 칸으로 붙는다(`FrameViewResources` · `FrameRecorder` 의 공통 단계). XML 에 시간 누적 패스를 더해도 코드를 고치지 않는다.
             *          기록 칸은 아는 역할이고 이 패스의 입력 역할과 겹치지 않으며, 레지스트리로 거는 그래픽스 패스(역할 바인딩)만 적는다. 지터 패스는 하나이고 TAA 는 지터를 적는다.
             */
            static uint32 validateAttachmentHistories( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const EngineTextureRole historyRole = pass._resolvedHistoryRole;
                    if ( pass._historyRole.empty() == false && historyRole == EngineTextureRole::Invalid )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassHistoryRoleUnknown", "[%#] pass '%#': unknown _historyRole '%#' - write an input role name (GBufferAlbedo for TAA and VolumetricClouds)",
                                         sourcePath, pass._name, pass._historyRole );
                        ++issueCount;
                    }
                    // 컴퓨트 종류(XML 이 셰이더를 고르는 Compute 포함)는 기록 역할 칸을 읽지 않는다 — RW 칸 셋이나 이름(`g_<출력>HistoryIndex`)으로 읽는다.
                    const bool bRegistryBinding = RenderPassTypeInfo::find( pass._type ).isComputePass() == false && pass._inputBinding == RenderPassInputBinding::Role;
                    if ( pass._historyRole.empty() == false && bRegistryBinding == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassHistoryRoleNotBound", "[%#] pass '%#': _historyRole needs a graphics pass with _inputBinding=\"Role\" - a name-bound pass reads g_<output>HistoryIndex",
                                         sourcePath, pass._name );
                        ++issueCount;
                    }
                    if ( historyRole != EngineTextureRole::Invalid && pass.findInputByRole( historyRole ) != nullptr )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassHistoryRoleIsInput", "[%#] pass '%#': history role %# is also an input role - the history would replace that input",
                                         sourcePath, pass._name, RenderPassInputSignature::getEngineTextureRoleName( historyRole ) );
                        ++issueCount;
                    }
                    if ( RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::TemporalJitter ) && pass._bTemporalJitter == SW_FALSE )
                    {
                        // 지터 없는 TAA 는 픽셀 안의 다른 자리를 모으지 못하고 흐리게만 한다(언리얼 · 유니티 · Godot 의 TAA 는 모두 투영을 지터한다)
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassTemporalJitterMissing", "[%#] TAA pass '%#': declare _bTemporalJitter=\"true\" - TAA accumulates jittered frames", sourcePath, pass._name );
                        ++issueCount;
                    }
                }
                // @p fnPassMatches 를 만족하는 패스의 첫 컬러 출력이 @p attachment 면 true 입니다.
                const auto isFirstOutputOfPass = [&desc]( const RenderPassAttachment& attachment, bool ( *fnPassMatches )( const RenderGraphPassDesc& ) )
                {
                    return ContainerUtil::containsIf( desc._listPass, [&attachment, fnPassMatches]( const RenderGraphPassDesc& pass )
                    { return fnPassMatches( pass ) && pass._listResolvedColorOutput.empty() == false && pass._listResolvedColorOutput[0]._attachment == attachment._name; } );
                };
                const auto isTemporalPass = []( const RenderGraphPassDesc& pass )
                { return pass._resolvedHistoryRole != EngineTextureRole::Invalid || pass._bTemporalJitter != SW_FALSE; };
                const auto isJitterPass = []( const RenderGraphPassDesc& pass )
                { return pass._bTemporalJitter != SW_FALSE; };
                for ( const RenderPassAttachment& attachment : desc._listAttachment )
                {
                    const bool bHistoryOutput = isFirstOutputOfPass( attachment, isTemporalPass );
                    if ( bHistoryOutput && attachment.hasHistory() == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentHistoryMissing",
                                         "[%#] attachment '%#' is the first output of a temporal pass (history role or _bTemporalJitter) - declare _history=\"FixedWeight\", \"Adaptive\" or \"Feedback\" (its copy lives across frames)",
                                         sourcePath, attachment._name );
                        ++issueCount;
                    }
                    // 픽셀마다 비율이 바뀌는 기록은 첫 표본의 남은 몫을 셀 수 없다. 그 정착은 지터 패스의 조건(`RenderTemporalAccumulation`)만 본다.
                    if ( attachment._history == RenderHistoryBlend::Adaptive && isFirstOutputOfPass( attachment, isJitterPass ) == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentHistoryAdaptiveWithoutJitter",
                                         "[%#] attachment '%#': _history=\"Adaptive\" needs the _bTemporalJitter pass (TAA) as its writer - its convergence is RenderTemporalAccumulation. Use FixedWeight for a pass blending by one weight",
                                         sourcePath, attachment._name );
                        ++issueCount;
                    }
                    // 기록은 쓰는 패스가 끝에 복사한다 — 쓰는 패스가 둘이면 어느 쪽 끝의 내용인지 정할 수 없다(언리얼 RDG 의 기록 추출도 패스 하나의 출력이다).
                    uint32 writerCount{ 0 };
                    for ( const RenderGraphPassDesc& pass : desc._listPass )
                    {
                        writerCount += ContainerUtil::containsIf( pass._listResolvedColorOutput, [&attachment]( const RenderGraphPassDesc::ResolvedAttachment& output )
                        { return output._attachment == attachment._name; } )
                                         ? 1u
                                         : 0u;
                    }
                    if ( attachment.hasHistory() && writerCount > 1 )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentHistoryTwoWriters", "[%#] attachment '%#': _history needs one writing pass - %# passes write it, so the copied frame is ambiguous",
                                         sourcePath, attachment._name, writerCount );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 2-0e) 그림자 패스의 깊이 첨부는 그림자 역할(ShadowMap · LocalShadowMap)을 적는다 — 그릴 타일(방향광 캐스케이드 · 점광 스폿)과 아틀라스 크기를 그 칸이 정한다.
             * @details 역할을 첨부 이름으로 짐작하지 않는다(이름을 바꾼 그림자 첨부가 장면 깊이로 읽혀 화면 크기로 만들어졌다). 언리얼은 그림자 투영 종류가 깊이 대상과 함께 정해진다.
             */
            static uint32 validateShadowDepthRoles( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const EngineTextureRole role        = pass._resolvedDepthRole;
                    const bool              bShadowRole = role == EngineTextureRole::ShadowMap || role == EngineTextureRole::LocalShadowMap;
                    if ( RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::ShadowDepthRole ) == false || bShadowRole )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassShadowDepthRole", "[%#] shadow pass '%#': depth attachment '%#' declares no shadow role - write _role=\"ShadowMap\" (directional cascades) or \"LocalShadowMap\" (point · spot tiles)",
                                     sourcePath, pass._name, pass._depthAttachment );
                    ++issueCount;
                }
                return issueCount;
            }

            /**
             * @brief 2-0f) 모멘트 패스는 그림자 깊이(ShadowMap)와 앞 패스의 모멘트(ShadowMoment) 가운데 하나만 읽는다. 셰이더는 ShadowMoment 칸이 걸렸는지로 가로 · 세로 단계를 고른다.
             * @details 계약 표는 두 역할을 모두 고를 수 있는 입력으로만 적는다(둘 중 하나라는 규칙을 적을 칸이 없다). 입력이 없으면 무효 번호를 읽고, 둘 다 적으면 깊이가 버려진다.
             */
            static uint32 validateShadowMomentInputs( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const bool bReadsDepth  = pass.findInputByRole( EngineTextureRole::ShadowMap ) != nullptr;
                    const bool bReadsMoment = pass.findInputByRole( EngineTextureRole::ShadowMoment ) != nullptr;
                    if ( RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::ShadowMomentInput ) == false || bReadsDepth != bReadsMoment )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassShadowMomentInput", "[%#] 패스 '%#': ShadowMoment 패스는 입력으로 그림자 깊이(역할 ShadowMap)나 앞 패스의 모멘트(역할 ShadowMoment) 하나만 읽는다 - %#",
                                     sourcePath, pass._name, bReadsDepth ? "둘 다 적었다" : "둘 다 없다" );
                    ++issueCount;
                }
                return issueCount;
            }

            /**
             * @brief 2-0c) 머티리얼 거르기(`_requiredMaterialDefine` · `_excludedMaterialDefine`)는 씬 메시를 그리는 패스만 적는다 — 다른 패스는 배치를 그리지 않아 읽는 쪽이 없다.
             *        같은 define 을 요구하면서 빼면 어느 배치도 그리지 않는다. 가중 누적(`WeightedTransparent`)이 그리는 배치를 정렬 반투명이 빼지 않으면 두 번 섞인다.
             */
            static uint32 validatePassMaterialFilters( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const bool bWritten = pass._requiredMaterialDefine.empty() == false || pass._excludedMaterialDefine.empty() == false;
                    if ( bWritten && RenderPassTypeInfo::find( pass._type ).shouldDrawSceneMeshes() == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassMaterialFilterNotMeshPass", "[%#] pass '%#': _requiredMaterialDefine / _excludedMaterialDefine filter scene mesh batches - a %# pass draws none",
                                         sourcePath, pass._name, pass._type );
                        ++issueCount;
                    }
                    const MaterialPassFilter& filter = pass._resolvedMaterialFilter;
                    for ( const string* const pDefine : { &filter._requiredDefine, &filter._excludedDefine } )
                    {
                        const utf8* const pTag = MaterialPermutation::findRenamedTag( *pDefine );
                        if ( pTag == nullptr )
                            continue;
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassMaterialFilterRenamedTag", "[%#] 패스 '%#': %# 는 이름이 바뀌었다 - %# 로 적는다", sourcePath, pass._name, *pDefine, pTag );
                        ++issueCount;
                    }
                    if ( filter._requiredDefine.empty() == false && filter._requiredDefine == filter._excludedDefine )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassMaterialFilterEmpty", "[%#] pass '%#' requires and excludes material define '%#' - it would draw nothing", sourcePath, pass._name,
                                         filter._requiredDefine );
                        ++issueCount;
                    }
                    const bool bSorted     = RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::SortedTransparency );
                    const bool bDrawsTwice = bSorted && filter._excludedDefine != kMaterialOrderIndependentDefine && ContainerUtil::containsIf( desc._listPass, []( const RenderGraphPassDesc& other )
                    { return RenderPassTypeInfo::find( other._type ).hasRule( RenderPassRule::WeightedTransparency ); } );
                    if ( bDrawsTwice )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassOrderIndependentDrawnTwice", "[%#] 패스 '%#': WeightedTransparent 패스가 있는 파이프라인은 _excludedMaterialDefine=\"%#\" 를 적어야 한다 - 없으면 같은 배치를 두 번 섞는다",
                                         sourcePath, pass._name, kMaterialOrderIndependentDefine );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 2-0b) 퍼뮤테이션 한 이름은 패스에 한 번이다. 퍼뮤테이션은 글이 열쇠라(`_base` 합치기) 자식이 값만 바꿔 더하면 옛 글과 새 글이 함께 남는다.
             * @details 같은 매크로를 두 값으로 정의하면 컴파일러가 어느 쪽을 쓸지 셰이더마다 다르고 쿠킹 해시도 갈린다 — 로드에서 멈춘다.
             */
            static uint32 validatePassPermutations( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    for ( const string& define : pass._listPermutation )
                    {
                        const string_view   name   = MaterialPermutation::getDefineName( define );
                        const string* const pFirst = VectorUtil::findIf( pass._listPermutation, [name]( const string& earlier )
                        { return MaterialPermutation::getDefineName( earlier ) == name; } );
                        if ( pFirst == &define )
                            continue;
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassPermutationDefinedTwice", "[%#] pass '%#': permutation '%#' is defined twice ('%#', '%#') - remove the old item (_op=\"Remove\") before adding the new value",
                                         sourcePath, pass._name, name, *pFirst, define );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /** @brief 서식 @p format 의 자리에 @p pName 을 넣은 이름을 intern 합니다. 실행이 프레임마다 이 열쇠를 쓰므로 로드 때 한 번 짓는다. */
            static hashed_string makeResolvedName( string_view format, const utf8* pName )
            {
                StringBuilder<constant::buffer::kMax128> builder;
                builder.appendFormat( format, pName );
                return hashed_string( builder.view() );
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
                    if ( isDepthAttachment( pOutput ) == false )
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

            /**
             * @brief 2-1b) 입력 역할 덮기(`_listInputRole`)는 이 패스의 입력 하나를 한 번만, 아는 역할 글로 덮는다. 이름 · RW 칸으로 거는 패스는 역할 칸이 없어 받지 않는다.
             * @details 모르는 글을 조용히 첨부 선언으로 넘기면 덮은 사람이 왜 안 걸리는지 모른다(첨부 `_role` 의 `AttachmentUnknownRoleMust` 와 같은 규칙).
             */
            static uint32 validatePassInputRoles( const RenderGraphPassDesc& pass, string_view sourcePath )
            {
                uint32     issueCount{ 0 };
                const bool bNotRoleBound = pass._inputBinding == RenderPassInputBinding::Name || RenderPassTypeInfo::find( pass._type ).isPipelineComputePass();
                if ( pass._listInputRole.empty() == false && bNotRoleBound )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassInputRoleNeedsRoleBinding", "[%#] pass '%#' (%#): _listInputRole needs a role-bound pass - name-bound and Compute passes bind inputs by name or RW slot",
                                     sourcePath, pass._name, pass._type );
                    ++issueCount;
                }
                for ( size_t index = 0; index < pass._listInputRole.size(); ++index )
                {
                    const RenderPassInputRoleOverride& entry = pass._listInputRole[index];
                    EngineTextureRole                  role{ EngineTextureRole::Invalid };
                    if ( VectorUtil::contains( pass._listInput, entry._input ) == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassInputRoleNotInput", "[%#] pass '%#': _listInputRole names '%#', which is not in _listInput", sourcePath, pass._name, entry._input );
                        ++issueCount;
                    }
                    if ( RenderPassInputSignature::tryParseAttachmentRole( entry._role, role ) == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassInputRoleUnknown", "[%#] pass '%#': input '%#' has unknown _role '%#' - write an input role name (SourceColor, BloomBright, ...)",
                                         sourcePath, pass._name, entry._input, entry._role );
                        ++issueCount;
                    }
                    for ( size_t earlier = 0; earlier < index; ++earlier )
                    {
                        if ( pass._listInputRole[earlier]._input != entry._input )
                            continue;
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassInputRoleRepeated", "[%#] pass '%#': input '%#' is overridden twice in _listInputRole", sourcePath, pass._name, entry._input );
                        ++issueCount;
                        break;
                    }
                }
                return issueCount;
            }

            /** @brief 2-1) 패스 하나의 타입 표기가 해석되는가, 입출력이 선언된 첨부를 가리키는가. */
            static uint32 validatePassTypeAndAttachments( const RenderPipelineDesc& desc, const RenderGraphPassDesc& pass, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                if ( RenderPassTypeInfo::find( pass._type ).isViewPass() == false )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassUnknownTypeNot", "[%#] pass '%#': type '%#' cannot be a view pass - write a view pass type name (frame pass types go in _listFramePass, internal slots nowhere)",
                                     sourcePath, pass._name, pass._type );
                    ++issueCount;
                }
                // 컴퓨트 구현은 표가 가진 종류만 고를 수 있다 — 없는 구현을 적으면 실행이 읽지 않는 칸이다.
                if ( pass._implementation == RenderPassExecutionMode::Compute && RenderPassTypeInfo::find( pass._type ).hasComputeImplementation() == false )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassNoComputeImplementation", "[%#] pass '%#': type '%#' has no compute implementation - _implementation must be Pixel", sourcePath, pass._name,
                                     pass._type );
                    ++issueCount;
                }
                // 후처리 머티리얼의 자리는 그 패스의 칸이다 — 다른 패스가 적으면 실행이 읽지 않고, 그 패스가 비우면 그릴 블렌더블을 고를 수 없다. 셰이더는 머티리얼이 준다.
                const bool bPostMaterialPass = RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::BlendableLocation );
                if ( bPostMaterialPass != ( pass._blendableLocation != PostProcessBlendableLocation::None ) )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassBlendableLocation", "[%#] pass '%#' (%#): _blendableLocation %# - PostProcessMaterial passes name one location, other passes leave it None", sourcePath,
                                     pass._name, pass._type, EnumNameCache::getEnumName( pass._blendableLocation ) );
                    ++issueCount;
                }
                if ( bPostMaterialPass && pass._shaderPath.empty() == false )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassPostMaterialShader", "[%#] pass '%#': a PostProcessMaterial pass draws the shaders of its blendable materials - leave _shaderPath empty", sourcePath, pass._name );
                    ++issueCount;
                }
                // 간접 인자 · 복사 목록은 프레임 자원의 접근이다 — 뷰 패스의 입출력은 첨부라 규칙 밖 접근이 없다.
                const bool bHasFrameAccess = pass._listIndirectArgs.empty() == false || pass._listCopySource.empty() == false || pass._listCopyDestination.empty() == false;
                if ( bHasFrameAccess )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassFrameAccessList", "[%#] pass '%#': _listIndirectArgs, _listCopySource and _listCopyDestination are only for frame passes (_listFramePass)", sourcePath,
                                     pass._name );
                    ++issueCount;
                }
                // 뷰 그래프는 뷰마다 다시 돌고 병렬로 기록한다 — 비동기 큐는 프레임 패스만 받는다(포크 · 조인을 뷰마다 되풀이할 자리가 없다).
                if ( pass._queue != RHIQueueType::Graphics )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassAsyncNotFramePass", "[%#] pass '%#': _queue AsyncCompute is only for frame passes (_listFramePass)", sourcePath, pass._name );
                    ++issueCount;
                }
                for ( const hashed_string& inputName : pass._listInput )
                {
                    if ( desc.findAttachment( inputName ) == nullptr )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassInputNotAttachments", "[%#] pass '%#': input '%#' is not in _listAttachment", sourcePath, pass._name, inputName );
                        ++issueCount;
                    }
                }
                issueCount += validatePassInputRoles( pass, sourcePath );
                for ( const hashed_string& outputName : pass._listOutput )
                {
                    // 스왑체인은 파이프라인이 선언하는 첨부가 아니라 디바이스가 주는 백버퍼다. 포맷이 대상마다 달라 PSO 를 대상 포맷마다 만드는
                    // 출력 패스(OutputPass)만 쓸 수 있다 — 다른 패스가 쓰면 PSO 의 렌더 타깃 포맷을 정할 근거가 없다(짐작하지 않는다).
                    if ( outputName == RenderGraphPassDesc::getSwapchainOutputName() )
                    {
                        if ( RenderPassTypeInfo::find( pass._type ).isOutputPass() == false )
                        {
                            const string listOutputType = joinPassTypeNames( []( const RenderPassTypeInfo& info )
                            { return info.isOutputPass(); } );
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassOnlyOutputPasses", "[%#] pass '%#': only output passes (%#) can write the Swapchain (type '%#')", sourcePath, pass._name, listOutputType,
                                             pass._type );
                            ++issueCount;
                        }
                        continue;
                    }
                    if ( desc.findAttachment( outputName ) == nullptr )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassOutputNotAttachments", "[%#] pass '%#': output '%#' is not in _listAttachment", sourcePath, pass._name, outputName );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 2-2) 뎁스 첨부: 비어 있는 것은 "일부러 뎁스를 안 쓴다" 는 뜻이라 정상이다. 다만 이름을 적었으면 그 첨부가 실재하고 뎁스 포맷이어야 한다.
             * @details 컬러 첨부를 뎁스로 바인딩하면 렌더 패스가 통째로 비호환이 된다. 뎁스를 출력에 적어 놓고 바인딩하지 않는 것도 앞뒤가 맞지 않는다.
             */
            static uint32 validatePassDepth( const RenderPipelineDesc& desc, const RenderGraphPassDesc& pass, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                if ( pass._depthAttachment.empty() == false )
                {
                    const RenderPassAttachment* pDepthAttachment = desc.findAttachment( pass._depthAttachment );
                    if ( pDepthAttachment == nullptr )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassDepthAttachmentNot", "[%#] pass '%#': depth attachment '%#' is not in _listAttachment",
                                         sourcePath, pass._name, pass._depthAttachment );
                        ++issueCount;
                    }
                    else if ( isDepthAttachment( pDepthAttachment ) == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassDepthAttachmentFormat", "[%#] pass '%#': depth attachment '%#' has format '%#' - it must be a depth format",
                                         sourcePath, pass._name, pass._depthAttachment, EnumNameCache::getEnumName( pDepthAttachment->_format ) );
                        ++issueCount;
                    }
                    return issueCount;
                }
                for ( const hashed_string& outputName : pass._listOutput )
                {
                    if ( isDepthAttachment( desc.findAttachment( outputName ) ) == false )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassDepthAttachmentDeclared", "[%#] pass '%#': depth attachment '%#' is declared as an output but _depthAttachment is empty "
                                                                                        "- as is, it draws without depth",
                                     sourcePath, pass._name, outputName );
                    ++issueCount;
                }
                return issueCount;
            }

            /** @brief 2) 패스마다 해석 값을 채우고 타입 · 입출력 · 뎁스를 검사합니다. */
            static uint32 resolveAndValidatePassAttachments( RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( RenderGraphPassDesc& pass : desc._listPass )
                {
                    resolvePass( desc, pass );
                    issueCount += validatePassTypeAndAttachments( desc, pass, sourcePath );
                    issueCount += validatePassDepth( desc, pass, sourcePath );
                }
                return issueCount;
            }

            /** @brief 2-2) 모듈 셰이더 목록의 경로는 비지 않고 겹치지 않아야 한다 — 쿠커가 경로마다 한 번 굽고, 런타임이 이 목록으로 모듈 패스의 프로그램을 거른다. */
            static uint32 validateModuleShaderList( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( size_t shaderIndex = 0; shaderIndex < desc._listExtensionShader.size(); ++shaderIndex )
                {
                    if ( desc._listExtensionShader[shaderIndex].empty() )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.ListExtensionShaderEmpty", "[%#] _listExtensionShader[%#] is empty", sourcePath, static_cast<uint32>( shaderIndex ) );
                        ++issueCount;
                        continue;
                    }
                    if ( VectorUtil::findIndex( desc._listExtensionShader, desc._listExtensionShader[shaderIndex] ) != shaderIndex )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.ListExtensionShaderListsTwice", "[%#] _listExtensionShader lists '%#' twice", sourcePath, desc._listExtensionShader[shaderIndex].path() );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /** @brief 3) 컬러 첨부가 여러 개인 패스는 MRT 로 묶인다. 포맷은 서로 달라도 되지만 개수에는 한계가 있다. */
            static uint32 validateColorOutputLimit( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const uint32 colorCount = static_cast<uint32>( pass._listResolvedColorOutput.size() ); // 패스 해석(2)이 깊이 아닌 출력만 담았다
                    if ( colorCount > kMaxColorAttachments )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassColorOutputsExceed", "[%#] pass '%#': %# color outputs exceed the limit (%#)",
                                         sourcePath, pass._name, colorCount, static_cast<uint32>( kMaxColorAttachments ) );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 3-0 · 3-0b) 한 패스의 출력(컬러 · 깊이)은 크기 · 샘플 수 · 해상도 공간이 같아야 하고, 원본(SourceColor)을 읽는 패스는 원본과 같은 공간에 쓴다.
             * @details 렌더 패스의 타깃은 한 크기다 — 나눗수가 다르면 D3D 는 렌더 패스를 거부하고 Vulkan 은 프레임버퍼를 못 만든다.
             *          해상도 공간(렌더 · 출력 — `RenderPassAttachment::_resolutionSpace`)을 렌더 → 출력으로 넘기는 것은 시간 누적의 기준 패스(`_bTemporalJitter` — TAA)만이다. 지터한 표본을 모아야 출력 픽셀을 채운다
             *          (언리얼 TAAU · TSR 이 1 차 · 2 차 화면 배율의 경계인 것과 같다). 그 밖의 패스가 공간을 넘기면 UV 로 늘린 그림이 TAAU 의 몫을 대신해 조용히 흐려진다. 깊이 · 속도 같은 원본 아닌 입력은 공간이 달라도 된다(UV 로 읽는다).
             */
            static uint32 validateOutputShapes( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const RenderPassAttachment* pFirst = nullptr;
                    forEachOpenedAttachment( desc, pass, [&]( const RenderPassAttachment& attachment )
                    {
                        if ( pFirst == nullptr )
                        {
                            pFirst = &attachment;
                            return;
                        }
                        const bool bSameSize = attachment._resolutionDivisor == pFirst->_resolutionDivisor && attachment._width == pFirst->_width && attachment._height == pFirst->_height;
                        if ( bSameSize == false )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassOutputsDivisorDivisor", "[%#] pass '%#': outputs '%#' (divisor %#) and '%#' (divisor %#) differ in size - all outputs of one pass must have the same size",
                                             sourcePath, pass._name, pFirst->_name, pFirst->_resolutionDivisor, attachment._name, attachment._resolutionDivisor );
                            ++issueCount;
                        }
                        if ( attachment._sampleCount != pFirst->_sampleCount )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassOutputsSampleCount", "[%#] 패스 '%#': 여는 첨부 '%#'(샘플 %#)와 '%#'(샘플 %#)의 샘플 수가 다르다 - 한 패스의 색 · 깊이는 샘플 수가 같아야 한다",
                                             sourcePath, pass._name, pFirst->_name, pFirst->_sampleCount, attachment._name, attachment._sampleCount );
                            ++issueCount;
                        }
                        if ( attachment._resolutionSpace != pFirst->_resolutionSpace )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassOutputsResolutionSpace", "[%#] pass '%#': outputs '%#' (%#) and '%#' (%#) are in different resolution spaces - all outputs of one pass share one space",
                                             sourcePath, pass._name, pFirst->_name, EnumNameCache::getEnumName( pFirst->_resolutionSpace ), attachment._name, EnumNameCache::getEnumName( attachment._resolutionSpace ) );
                            ++issueCount;
                        }
                    } );
                    // 지터를 빠뜨린 TAA 는 PassTemporalJitterMissing 이 이미 냈다 — 같은 결함을 두 번 세지 않는다.
                    const bool bJitterPass = pass._bTemporalJitter != SW_FALSE || RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::TemporalJitter );
                    if ( pFirst == nullptr || bJitterPass )
                        continue;
                    for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                    {
                        if ( input._role != EngineTextureRole::SourceColor )
                            continue;
                        const RenderPassAttachment* pSource = desc.findAttachment( input._attachment );
                        if ( pSource == nullptr || pSource->_resolutionSpace == pFirst->_resolutionSpace )
                            continue;
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassSourceResolutionSpace", "[%#] pass '%#' (%#): source '%#' is in the %# space but the output '%#' is in the %# space - only the temporal jitter pass (_bTemporalJitter, TAA) moves colour from the render to the output space",
                                         sourcePath, pass._name, pass._type, pSource->_name, EnumNameCache::getEnumName( pSource->_resolutionSpace ), pFirst->_name, EnumNameCache::getEnumName( pFirst->_resolutionSpace ) );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 3-0c) 멀티샘플 첨부는 그 첨부를 여는 패스와 푸는 패스(`SceneColorCopy` 의 원본)만 쓴다. 푸는 출력은 단일 샘플이고 원본과 형식이 같다.
             * @details 셰이더 쪽에 샘플을 읽는 텍스처 형식(Texture2DMS)이 없어 그 밖의 입력은 걸 뷰가 없다. 리졸브 명령은 형식을 바꾸지 못한다(`RHICheckedTextureBlit`). 여기서 막지 않으면
             *          프레임마다 RHI 거절 로그만 남고 화면이 빈다.
             */
            static uint32 validateMultisampleUses( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderPassAttachment& attachment : desc._listAttachment )
                {
                    const bool bUnordered = RenderGraphPassDesc::isUnorderedAccessAttachment( desc._listPass, attachment._name, true ) || RenderGraphPassDesc::isUnorderedAccessAttachment( desc._listPass, attachment._name, false );
                    if ( attachment.isMultisample() == false || bUnordered == false )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.AttachmentMultisampleUnordered", "[%#] 첨부 '%#': 컴퓨트가 RW 로 쓰거나 읽는 첨부는 멀티샘플일 수 없다", sourcePath, attachment._name );
                    ++issueCount;
                }
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const bool                  bCopiesSource  = RenderPassTypeInfo::find( pass._type ).isSourceCopy();
                    const RenderPassAttachment* pResolveSource = nullptr;
                    for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                    {
                        const RenderPassAttachment* pInput       = desc.findAttachment( input._attachment );
                        const bool                  bMultisample = pInput != nullptr && pInput->isMultisample();
                        if ( bMultisample == false || pass.usesAttachmentAsTarget( input._attachment ) )
                            continue;
                        if ( bCopiesSource && input._role == EngineTextureRole::SourceColor )
                        {
                            pResolveSource = pInput;
                            continue;
                        }
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassReadsMultisample", "[%#] 패스 '%#'(%#): 입력 '%#' 는 멀티샘플 첨부라 셰이더가 읽을 수 없다 - SceneColorCopy 패스로 단일 샘플 첨부에 푼 뒤 그것을 읽는다",
                                         sourcePath, pass._name, pass._type, input._attachment );
                        ++issueCount;
                    }
                    if ( bCopiesSource == false )
                        continue;
                    forEachOpenedAttachment( desc, pass, [&]( const RenderPassAttachment& output )
                    {
                        const bool bFormatDiffers = pResolveSource != nullptr && pResolveSource->_format != output._format;
                        if ( output.isMultisample() == false && bFormatDiffers == false )
                            return;
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassResolveTarget", "[%#] 패스 '%#': 출력 '%#'(%#, 샘플 %#)에 복사할 수 없다 - 출력은 단일 샘플이고, 멀티샘플을 풀 때는 원본과 형식이 같아야 한다",
                                         sourcePath, pass._name, output._name, EnumNameCache::getEnumName( output._format ), output._sampleCount );
                        ++issueCount;
                    } );
                }
                return issueCount;
            }

            /**
             * @brief 3-1 · 3-2) 컬러를 그리는 패스(DrawsDeclaredColor)는 선언한 컬러 출력에 그리고, G버퍼는 알베도 · 노멀 · 머티리얼을 한 MRT 패스로 쓴다.
             * @details 컬러 출력이 없으면 그릴 곳이 없다(없는 첨부의 핸들 0 은 무효라 그 패스가 빠진다). G버퍼의 컬러 수가 표의 값과 다르면
             *          PSO 와 렌더 패스가 어긋나거나, 노멀이 없어 Lighting · SSAO 가 읽을 것이 없다.
             */
            static uint32 validateGeometryColorOutputs( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    // 컬러를 그리는 패스(표의 DrawsDeclaredColor — 지오메트리 · 하늘 · 외곽선 껍질 · TAA · 일반 풀스크린)는 선언한 컬러 출력에 그린다.
                    // 실행은 이름으로 타깃을 짐작하지 않으므로 선언이 없으면 그릴 곳이 없다(짐작하면 없는 첨부의 핸들 0, 곧 백버퍼를 연다).
                    const bool bDrawsColor = RenderPassTypeInfo::find( pass._type ).isViewPass() &&
                                             RenderPassTypeInfo::find( pass._type ).usesDeclaredColor();
                    if ( bDrawsColor && pass._listResolvedColorOutput.empty() )
                    {
                        SW_LOG_ERROR_ID( "Renderer.PassNoColorOutput", "[%#] pass '%#' (%#): no color output - this pass draws to the color attachments declared in _listOutput",
                                         sourcePath, pass._name, pass._type );
                        ++issueCount;
                    }
                    // 표가 MRT 수를 정한 종류(G버퍼 · 가중 누적)는 셰이더가 그 수만큼 타깃을 쓴다.
                    const uint32 expectedColorCount = RenderPassTypeInfo::find( pass._type ).getColorTargetCount();
                    const bool   bFixedColorCount   = expectedColorCount > 1;
                    const bool   bCountMatches      = pass._listResolvedColorOutput.empty() || pass._listResolvedColorOutput.size() == expectedColorCount;
                    if ( bFixedColorCount == false || bCountMatches )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassColorOutputsG", "[%#] pass '%#' (%#): %# color outputs - this pass writes %# targets in one MRT pass",
                                     sourcePath, pass._name, pass._type, static_cast<uint32>( pass._listResolvedColorOutput.size() ), expectedColorCount );
                    ++issueCount;
                }
                issueCount += validateGBufferLayout( desc, sourcePath );
                return issueCount;
            }

            /**
             * @brief 3-1) G버퍼 패스의 출력이 명세(`GBufferLayout::AttachmentDesc` 판 `kVersion`)와 같은가 — MRT 슬롯마다 첨부의 포맷 · 클리어 값.
             * @details 셰이더는 명세의 슬롯 순서 · 인코딩으로 쓰고(SV_TARGET0 ..) PSO 포맷도 명세에서 온다. 첨부 이름은 파이프라인이 고른다(역할로 읽는다).
             *          XML 의 포맷이 다르면 PSO 와 첨부가 어긋나고, 클리어 값이 다르면 "그려지지 않은 픽셀" 표시(알파 0)가 깨진다 — 로드 오류로 막는다.
             */
            static uint32 validateGBufferLayout( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    if ( RenderPassTypeInfo::find( pass._type ).usesGBufferLayout() == false || pass._listResolvedColorOutput.size() != GBufferLayout::kAttachmentCount )
                        continue;
                    for ( uint32 slot = 0; slot < GBufferLayout::kAttachmentCount; ++slot )
                    {
                        const GBufferLayout::AttachmentDesc& attachmentDesc = GBufferLayout::kArrAttachment[slot];
                        const hashed_string&                 outputName     = pass._listResolvedColorOutput[slot]._attachment;
                        const RenderPassAttachment*          pAttachment    = desc.findAttachment( outputName );
                        const bool                           bFormatMatches = pAttachment != nullptr && pAttachment->_format == attachmentDesc._format;
                        const float4                         clear          = pAttachment != nullptr ? pAttachment->_clearColor : float4{};
                        // 장면 색 칸(자체 발광)의 클리어는 파이프라인의 배경색이다 — 표가 정하지 않는다.
                        const bool bClearMatches = pAttachment != nullptr && ( attachmentDesc._bPipelineClear != 0 || ( clear._x == attachmentDesc._clearColor._x && clear._y == attachmentDesc._clearColor._y &&
                                                                                                                        clear._z == attachmentDesc._clearColor._z && clear._w == attachmentDesc._clearColor._w ) );
                        if ( bFormatMatches && bClearMatches )
                            continue;
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.GBufferLayoutMismatch", "[%#] pass '%#': G-buffer slot %# ('%#', %#) must be %# cleared to 0 by the G-buffer layout v%#%#",
                                         sourcePath, pass._name, slot, outputName.c_str(), attachmentDesc._pName, EnumNameCache::getEnumName( attachmentDesc._format ), GBufferLayout::kVersion,
                                         pAttachment == nullptr ? " - the attachment is not declared" : ( bFormatMatches ? " - its clear color differs" : " - its format differs" ) );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 3-3) 화면 속도 출력(Velocity 역할)은 깊이를 쓰는 불투명 지오메트리 패스(`WritesVelocity`)만 선언하고, 첨부는 명세의 포맷 · 클리어 값(`GBufferLayout::kVelocitySlot`)이다.
             * @details 포워드 패스의 셰이더는 색을 `SV_TARGET0`, 속도를 `SV_TARGET1` 에 쓴다(binding_output.hlsli) — 컬러 출력이 [색, 속도] 둘이 아니면 PSO 와 타깃이 어긋난다.
             *          G버퍼는 명세의 슬롯 순서를 `validateGBufferLayout` 이 본다. 클리어 0 은 "그리지 않은 픽셀 = 움직임 없음" 이고 읽는 쪽(TAA · 모션 블러)은 깊이 1 로 그 픽셀을 가린다.
             */
            static uint32 validateVelocityOutputs( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32                               issueCount{ 0 };
                const GBufferLayout::AttachmentDesc& velocityAttachmentDesc = GBufferLayout::kArrAttachment[GBufferLayout::kVelocitySlot];
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const vector<RenderGraphPassDesc::ResolvedAttachment>& listColor = pass._listResolvedColorOutput;
                    for ( size_t outputIndex = 0; outputIndex < listColor.size(); ++outputIndex )
                    {
                        if ( listColor[outputIndex]._role != EngineTextureRole::Velocity )
                            continue;
                        const hashed_string& outputName = listColor[outputIndex]._attachment;
                        if ( RenderPassTypeInfo::find( pass._type ).writesVelocity() == false )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.VelocityWriterType", "[%#] pass '%#' (%#) writes velocity '%#' - only opaque geometry passes that write depth (GBuffer, ForwardOpaque, ForwardOnlyOpaque) do",
                                             sourcePath, pass._name, pass._type, outputName.c_str() );
                            ++issueCount;
                        }
                        const RenderPassAttachment* pAttachment  = desc.findAttachment( outputName );
                        const float4                clear        = pAttachment != nullptr ? pAttachment->_clearColor : float4{};
                        const bool                  bFormatMatch = pAttachment != nullptr && pAttachment->_format == velocityAttachmentDesc._format && clear._x == 0.0f && clear._y == 0.0f;
                        if ( bFormatMatch == false )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.VelocityFormat", "[%#] pass '%#': velocity '%#' must be %# cleared to 0 (G-buffer layout v%#)", sourcePath, pass._name,
                                             outputName.c_str(), EnumNameCache::getEnumName( velocityAttachmentDesc._format ), GBufferLayout::kVersion );
                            ++issueCount;
                        }
                        const bool bForwardShape = RenderPassTypeInfo::find( pass._type ).usesGBufferLayout() || ( listColor.size() == 2 && outputIndex == 1 );
                        if ( bForwardShape == false )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.VelocityOutputSlot", "[%#] pass '%#' (%#): velocity must be the second of exactly two color outputs (color, velocity) - the shader writes SV_TARGET1",
                                             sourcePath, pass._name, pass._type );
                            ++issueCount;
                        }
                    }
                }
                return issueCount;
            }

            /**
             * @brief 4) 풀스크린 패스의 입력이 그 타입의 계약과 맞는가. "선언만 있고 아무도 안 읽는 입력" 을 여기서 잡는다.
             * @details 그런 입력은 오류 없이 지나가고, 그것을 만드는 패스(예: SSAO)만 매 프레임 돌고 버려진다. 실행은 같은 해석(_listResolvedInput)을 그대로 건다.
             */
            static uint32 validateInputContracts( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const RenderPassInputSignature* pContract = RenderPassInputSignature::find( pass._type );
                    if ( pContract == nullptr )
                        continue;

                    uint32 sourceColorCount{ 0 };
                    for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                    {
                        const EngineTextureRole role = input._role;
                        if ( role == EngineTextureRole::SourceColor )
                            ++sourceColorCount;
                        if ( pContract->hasRole( role ) )
                            continue;
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassInputRoleNot", "[%#] pass '%#' (%#): input '%#' (role %#) is not read by this pass type - it is declared but never bound",
                                         sourcePath, pass._name, pass._type, input._attachment.c_str(), RenderPassInputSignature::getEngineTextureRoleName( role ) );
                        ++issueCount;
                    }
                    if ( sourceColorCount > 1 )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassColorInputsProcess", "[%#] pass '%#' (%#): %# color inputs to process (SourceColor role) - the shader reads only one",
                                         sourcePath, pass._name, pass._type, sourceColorCount );
                        ++issueCount;
                    }
                    for ( uint32 requiredIndex = 0; requiredIndex < pContract->_requiredCount; ++requiredIndex )
                    {
                        const EngineTextureRole required = pContract->_arrRequired[requiredIndex];
                        if ( pass.findInputByRole( required ) != nullptr )
                            continue;
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassRequiredInputRole", "[%#] pass '%#' (%#): required input (role %#) is not declared - the shader reads kInvalidIndex",
                                         sourcePath, pass._name, pass._type, RenderPassInputSignature::getEngineTextureRoleName( required ) );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 3-3 · 3-4) Canvas(화면 2D)는 주 출력(Swapchain)에 그리고 Swapchain 을 쓰는 마지막 패스여야 하며, 하늘은 뎁스 첨부가 있어야 한다.
             * @details 뒤에 Swapchain 을 쓰는 패스가 있으면 UI 가 덮이고, 스크린샷 캡처 → 백버퍼 복사(마지막 Swapchain 쓰기 패스 끝)가 UI 앞에서 일어난다.
             *          UI 가 없는 파이프라인(Canvas 없음)은 허용한다. 하늘은 깊이 테스트로 빈 곳만 칠한다 — 뎁스 첨부가 없으면 장면 위를 통째로 덮는다.
             */
            static uint32 validateCanvasAndSky( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32                     issueCount{ 0 };
                const RenderGraphPassDesc* pCanvas = nullptr;
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const bool bWritesSwapchain = VectorUtil::contains( pass._listOutput, RenderGraphPassDesc::getSwapchainOutputName() );
                    if ( RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::SwapchainLast ) )
                    {
                        if ( bWritesSwapchain == false )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassCanvasOutputNot", "[%#] pass '%#' (Canvas): the output is not the Swapchain - Canvas draws to the main output", sourcePath, pass._name );
                            ++issueCount;
                        }
                        pCanvas = &pass;
                        continue;
                    }
                    if ( pCanvas != nullptr && bWritesSwapchain )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassWritesSwapchainAfter", "[%#] pass '%#': writes the Swapchain after Canvas '%#' - Canvas must be the last pass that writes the Swapchain (the UI would be covered)",
                                         sourcePath, pass._name, pCanvas->_name );
                        ++issueCount;
                    }
                }
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    if ( RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::DepthAttachment ) == false || pass._depthAttachment.empty() == false )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassSkyDepthAttachmentEmpty", "[%#] pass '%#' (Sky): _depthAttachment is empty - the sky paints only where nothing was drawn, using the depth test", sourcePath, pass._name );
                    ++issueCount;
                }
                return issueCount;
            }

            /**
             * @brief 3-4b) froxel 패스 둘(VolumetricFog · VolumetricFogIntegrate)의 출력과 안개 패스의 FogVolume 입력은 셰이더의 격자 크기(binding_slots.hlsli 11 절 — X × (Y × 깊이 조각))로 고정한 첨부다.
             * @details 크기가 다르면 셰이더가 다른 칸을 읽는다. 첨부 크기는 XML 만 정하므로 여기서 한 번 거절하고, 패스 실행은 크기를 다시 보지 않는다.
             */
            static uint32 validateFogVolumeExtents( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                auto   validateExtent = [&]( const RenderGraphPassDesc& pass, const hashed_string& attachmentName )
                {
                    const RenderPassAttachment* pAttachment = desc.findAttachment( attachmentName );
                    const bool                  bNothingToReport =
                        pAttachment == nullptr || ( pAttachment->_width == SW_FOG_VOLUME_DIM_X && pAttachment->_height == SW_FOG_VOLUME_DIM_Y * SW_FOG_VOLUME_DIM_Z );
                    if ( bNothingToReport )
                        return;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassFogVolumeExtent", "[%#] pass '%#' (%#): '%#' is %# x %# - the froxel grid needs _width=\"%#\" _height=\"%#\" (binding_slots.hlsli SW_FOG_VOLUME_DIM_*)",
                                     sourcePath, pass._name, pass._type, pAttachment->_name, pAttachment->_width, pAttachment->_height, SW_FOG_VOLUME_DIM_X, SW_FOG_VOLUME_DIM_Y * SW_FOG_VOLUME_DIM_Z );
                    ++issueCount;
                };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    if ( RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::FogVolumeOutput ) )
                    {
                        for ( const hashed_string& outputName : pass._listOutput )
                        {
                            validateExtent( pass, outputName );
                        }
                        continue;
                    }
                    for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                    {
                        if ( input._role == EngineTextureRole::FogVolume )
                            validateExtent( pass, input._attachment );
                    }
                }
                return issueCount;
            }

            /** @brief 3-4c) 먼 구름 맵(CloudFarBake 출력)은 고정 크기 첨부다. 폭이 바람의 다시 굽기 칸과 열 묶음의 폭을 정하고, 앞 프레임의 열이 남아야 해 `_loadOp="Load"` 다. */
            static uint32 validateCloudFarExtent( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    if ( RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::FixedSizeLoadOutput ) == false )
                        continue;
                    for ( const hashed_string& outputName : pass._listOutput )
                    {
                        const RenderPassAttachment* pAttachment = desc.findAttachment( outputName );
                        if ( pAttachment == nullptr )
                            continue;
                        const bool bFixedSize = pAttachment->_width > 0 && pAttachment->_height > 0;
                        if ( bFixedSize && pAttachment->_loadOp == RHIRenderPassLoadOp::Load )
                            continue;
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassCloudFarExtent", "[%#] pass '%#': '%#' needs a fixed _width and _height and _loadOp=\"Load\" (the map is baked in column slices)", sourcePath,
                                         pass._name, pAttachment->_name );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 3-5) 후처리 품질로 건너뛰는 패스(`_minPostQuality`)는 후처리를 끈 뷰처럼 건너뛸 수 있는 타입(`shouldSkipWithoutPostProcess` — 출력이 원본을 가리키거나 없다)만이다.
             * @details 다른 타입을 건너뛰면 출력 첨부에 지난 프레임 값이 남는다.
             */
            static uint32 validateMinPostQuality( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    const bool bSkippable = RenderPassTypeInfo::find( pass._type ).shouldSkipWithoutPostProcess();
                    if ( pass._minPostQuality < 0 )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassMinPostQualityMustGreater", "[%#] pass '%#': _minPostQuality %# - must be 0 or greater", sourcePath, pass._name, pass._minPostQuality );
                        ++issueCount;
                    }
                    else if ( pass._minPostQuality > 0 && bSkippable == false )
                    {
                        const string listSkippableType = joinPassTypeNames( []( const RenderPassTypeInfo& info )
                        { return info.shouldSkipWithoutPostProcess(); } );
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassMinPostQualityAcceptedOnly", "[%#] pass '%#' (%#): _minPostQuality is accepted only for types whose post-processing can be skipped (%#)", sourcePath,
                                         pass._name, pass._type, listSkippableType );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 꺼지면 출력 이름이 바뀌는 패스(3-6 원본을 가리킴 · 3-7 없음)의 공통 검사 — 컬러 출력이 하나이고, 그 출력을 쓰는 패스가 자기 하나다.
             * @param pWhenOff 꺼진 뷰에서 출력 이름이 어떻게 되는지(오류 글의 끝)
             * @return 컬러 출력 이름입니다. 컬러 출력이 하나가 아니면 그것만 알리고 nullptr 이다.
             */
            static const hashed_string* validateSwitchedOutput( const RenderPipelineDesc& desc, size_t passIndex, const utf8* pWhenOff, string_view sourcePath, uint32& inoutIssueCount )
            {
                const RenderGraphPassDesc& pass = desc._listPass[passIndex];
                if ( pass._listResolvedColorOutput.size() != 1 )
                {
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassNeedsOneColor", "[%#] pass '%#' (%#): needs one color output - when the effect is off %#", sourcePath, pass._name, pass._type, pWhenOff );
                    ++inoutIssueCount;
                    return nullptr;
                }
                const hashed_string& outputName = pass._listResolvedColorOutput[0]._attachment;
                for ( size_t otherIndex = 0; otherIndex < desc._listPass.size(); ++otherIndex )
                {
                    const RenderGraphPassDesc& other = desc._listPass[otherIndex];
                    if ( otherIndex == passIndex || VectorUtil::contains( other._listOutput, outputName ) == false )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassAlsoWritesOutput", "[%#] pass '%#' also writes '%#', the output of '%#' (%#) - when the effect is off %#", sourcePath, other._name, outputName, pass._name,
                                     pass._type, pWhenOff );
                    ++inoutIssueCount;
                }
                return &outputName;
            }

            /**
             * @brief 3-6) 꺼지면 원본을 가리키는 패스(BypassesToSource)는 원본(SourceColor 입력) 하나와 컬러 출력 하나를 갖고, 둘은 형식 · 나눗수가 같다.
             *        그 출력을 쓰는 패스는 자기 하나이고, 뒤의 패스가 원본을 다시 쓰지 않는다.
             * @details 꺼진 뷰에서는 출력 이름이 원본 텍스처를 가리킨다(`TransientAttachmentPool::forward`). 형식 · 크기가 다르면 읽는 쪽 PSO · 텍셀 크기와 어긋나고,
             *          출력을 다른 패스도 쓰면 그 쓰기가 원본을 덮고, 뒤에서 원본을 쓰면 출력을 읽는 쪽이 나중 판을 읽는다.
             */
            static uint32 validateBypassPasses( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( size_t passIndex = 0; passIndex < desc._listPass.size(); ++passIndex )
                {
                    const RenderGraphPassDesc& pass = desc._listPass[passIndex];
                    if ( RenderPassTypeInfo::find( pass._type ).shouldBypassToSource() == false )
                        continue;
                    // 톤맵 대신 자리는 원본을 가리키는 끄기가 없다 — 톤맵 출력 위에 그리므로 꺼지면 아무것도 하지 않는다(validatePostProcessMaterialPasses 가 본다).
                    if ( pass._blendableLocation == PostProcessBlendableLocation::ReplacingTonemap )
                        continue;
                    const RenderGraphPassDesc::ResolvedAttachment* pSource     = nullptr;
                    uint32                                         sourceCount = 0;
                    for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                    {
                        if ( input._role != EngineTextureRole::SourceColor )
                            continue;
                        pSource = &input;
                        ++sourceCount;
                    }
                    if ( sourceCount != 1 )
                        continue; // 원본이 없거나 둘이면 입력 계약 검사(4)가 이미 알렸다(이 타입들은 원본이 필수 입력이다)
                    if ( pass._listResolvedColorOutput.empty() )
                        continue; // 컬러 출력이 없으면 3-1 · 3-2 가 이미 알렸다(이 타입들은 모두 DrawsDeclaredColor 다)
                    const hashed_string* const pOutputName = validateSwitchedOutput( desc, passIndex, "the output names the source", sourcePath, issueCount );
                    if ( pOutputName == nullptr )
                        continue;
                    const hashed_string&        outputName = *pOutputName;
                    const hashed_string&        sourceName = pSource->_attachment;
                    const RenderPassAttachment* pOutput    = desc.findAttachment( outputName );
                    const RenderPassAttachment* pSourceAtt = desc.findAttachment( sourceName );
                    const bool                  bSameShape = pOutput != nullptr && pSourceAtt != nullptr && pOutput->_format == pSourceAtt->_format && pOutput->_resolutionDivisor == pSourceAtt->_resolutionDivisor &&
                                                             pOutput->_width == pSourceAtt->_width && pOutput->_height == pSourceAtt->_height;
                    if ( bSameShape == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassOutputSourceDiffer", "[%#] pass '%#' (%#): output '%#' and source '%#' differ in format or divisor - when the effect is off the output names the source",
                                         sourcePath, pass._name, pass._type, outputName, sourceName );
                        ++issueCount;
                    }
                    for ( size_t otherIndex = passIndex + 1; otherIndex < desc._listPass.size(); ++otherIndex )
                    {
                        const RenderGraphPassDesc& other = desc._listPass[otherIndex];
                        if ( VectorUtil::contains( other._listOutput, sourceName ) )
                        {
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassWritesAfterReads", "[%#] pass '%#' writes '%#' after '%#' (%#) reads it - readers of '%#' would see the later version when the effect is off", sourcePath,
                                             other._name, sourceName, pass._name, pass._type, outputName );
                            ++issueCount;
                        }
                    }
                }
                return issueCount;
            }

            /**
             * @brief 3-9) 데칼 패스의 컬러 출력은 DBufferA · B · C 셋이고 이 차례다 — 셰이더가 SV_TARGET0..2 에 그 칸의 프리멀티플라이 값으로 쓴다(decal.hlsl).
             * @details 다른 첨부(G버퍼 · 장면 색)에 쓰면 베이스 패스가 섞을 값이 아니라 데칼 값이 그대로 덮인다. 베이스 패스가 같은 셋을 선택 입력으로 읽는다.
             */
            static uint32 validateDecalPasses( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32                  issueCount{ 0 };
                const EngineTextureRole arrExpected[] = { EngineTextureRole::DBufferA, EngineTextureRole::DBufferB, EngineTextureRole::DBufferC };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    if ( RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::DBufferOutputs ) == false )
                        continue;
                    bool bShape = pass._listResolvedColorOutput.size() == SW_COUNT_OF( arrExpected );
                    for ( size_t index = 0; bShape && index < SW_COUNT_OF( arrExpected ); ++index )
                    {
                        bShape = pass._listResolvedColorOutput[index]._role == arrExpected[index];
                    }
                    if ( bShape )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassDecalOutputs", "[%#] pass '%#' (Decal): outputs must be the DBufferA, DBufferB and DBufferC attachments in that order - the base pass blends them into the surface",
                                     sourcePath, pass._name );
                    ++issueCount;
                }
                return issueCount;
            }

            /**
             * @brief 3-8) 후처리 머티리얼 패스는 자리마다 하나다. 톤맵 대신 자리는 출력 하나를 앞의 패스(톤맵)가 이미 썼어야 한다 — 그 위에 무게만큼 덮는다.
             * @details 같은 자리의 패스가 둘이면 같은 블렌더블을 두 번 그린다. 톤맵 대신 자리의 출력을 아무도 앞에서 쓰지 않으면 무게 1 미만에서 지난 프레임 값과 섞인다.
             */
            static uint32 validatePostProcessMaterialPasses( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( size_t passIndex = 0; passIndex < desc._listPass.size(); ++passIndex )
                {
                    const RenderGraphPassDesc& pass = desc._listPass[passIndex];
                    if ( RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::BlendableLocation ) == false || pass._blendableLocation == PostProcessBlendableLocation::None )
                        continue;
                    if ( pass._blendableLocation != PostProcessBlendableLocation::ReplacingTonemap )
                        continue;
                    if ( pass._listResolvedColorOutput.size() != 1 )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassPostMaterialReplacingOutputs", "[%#] pass '%#': a ReplacingTonemap pass draws over one tonemapped output", sourcePath, pass._name );
                        ++issueCount;
                        continue;
                    }
                    const hashed_string& outputName = pass._listResolvedColorOutput[0]._attachment;
                    bool                 bWritten   = false;
                    for ( size_t earlierIndex = 0; earlierIndex < passIndex; ++earlierIndex )
                    {
                        bWritten = bWritten || VectorUtil::contains( desc._listPass[earlierIndex]._listOutput, outputName );
                    }
                    if ( bWritten == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.PassPostMaterialReplacingBase", "[%#] pass '%#': output '%#' is not written by an earlier pass - ReplacingTonemap draws over the tonemap output", sourcePath,
                                         pass._name, outputName );
                        ++issueCount;
                    }
                }
                return issueCount;
            }

            /**
             * @brief 3-7) 꺼지면 출력이 없는 패스(OmittedWhenOff)는 컬러 출력 하나를 혼자 쓰고, 그 출력을 읽는 패스는 모두 그 역할을 선택 입력으로만 받는다.
             * @details 꺼진 뷰에서는 출력 이름이 아무 첨부도 가리키지 않는다(`TransientAttachmentPool::markAbsent`). 읽는 쪽은 그 역할을 바인딩하지 않아 셰이더 기본값(AO = 1)을 쓴다 —
             *          필수 입력이거나 계약이 없는 패스가 읽으면 그 기본값이 없다.
             */
            static uint32 validateOmittedPasses( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( size_t passIndex = 0; passIndex < desc._listPass.size(); ++passIndex )
                {
                    const RenderGraphPassDesc& pass = desc._listPass[passIndex];
                    if ( RenderPassTypeInfo::find( pass._type ).isOmittedWhenOff() == false )
                        continue;
                    const hashed_string* const pOutputName = validateSwitchedOutput( desc, passIndex, "that output is absent", sourcePath, issueCount );
                    if ( pOutputName == nullptr )
                        continue;
                    const hashed_string& outputName = *pOutputName;
                    for ( size_t otherIndex = 0; otherIndex < desc._listPass.size(); ++otherIndex )
                    {
                        if ( otherIndex == passIndex )
                            continue;
                        const RenderGraphPassDesc&      other     = desc._listPass[otherIndex];
                        const RenderPassInputSignature* pContract = RenderPassInputSignature::find( other._type );
                        for ( const RenderGraphPassDesc::ResolvedAttachment& input : other._listResolvedInput )
                        {
                            if ( input._attachment != outputName )
                                continue;
                            const EngineTextureRole role          = input._role;
                            const bool              bOptionalRead = pContract != nullptr && pContract->hasRole( role ) && pContract->isRequired( role ) == false;
                            if ( bOptionalRead )
                                continue;
                            SW_LOG_ERROR_ID( "RenderPipelineAsset.PassReadsRoleNot", "[%#] pass '%#' reads '%#' (role %#) not as an optional input - when '%#' (%#) is off that input is absent", sourcePath, other._name,
                                             outputName, RenderPassInputSignature::getEngineTextureRoleName( role ), pass._name, pass._type );
                            ++issueCount;
                        }
                    }
                }
                return issueCount;
            }

            /**
             * @brief 3-10) SSAO 패스는 노멀을 G버퍼에서 읽거나(GBufferNormal 입력) 깊이에서 복원한다(`SW_AO_NORMAL_FROM_DEPTH=1`, gtao.hlsl). 둘 중 하나만이다.
             * @details 노멀 입력이 없는데 퍼뮤테이션도 없으면 셰이더가 걸리지 않은 노멀(+z)로 가림을 잰다. 포워드 파이프라인은 G버퍼가 없어 깊이에서 복원한다(유니티 URP SSAO 의 Depth 소스).
             */
            static uint32 validateAmbientOcclusionNormals( const RenderPipelineDesc& desc, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderGraphPassDesc& pass : desc._listPass )
                {
                    if ( RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::AmbientOcclusionNormalSource ) == false )
                        continue;
                    const bool bGBufferNormal = pass.findInputByRole( EngineTextureRole::GBufferNormal ) != nullptr;
                    const bool bFromDepth     = VectorUtil::contains( pass._listPermutation, kAmbientOcclusionNormalFromDepthDefine );
                    if ( bGBufferNormal != bFromDepth )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.PassAONormalSource", "[%#] pass '%#' (SSAO): read GBufferNormal or add %# (gtao.hlsl) to _listPermutation - exactly one normal source", sourcePath, pass._name,
                                     kAmbientOcclusionNormalFromDepthDefine );
                    ++issueCount;
                }
                return issueCount;
            }

            /**
             * @brief 3-11) `_listUnsupportedFeature` 에 적은 기능은 그 패스가 없어야 한다. 패스를 더하고 선언을 지우지 않으면 지원 표가 거짓이 된다.
             * @details 빠진 선언(패스도 선언도 없음)은 쿠커가 본다(`RenderPipelineAsset::findUndeclaredFeature`).
             */
            static uint32 validateUnsupportedFeatures( const RenderPipelineAsset& asset, string_view sourcePath )
            {
                uint32 issueCount{ 0 };
                for ( const RenderPipelineFeature feature : asset.getDesc()._listUnsupportedFeature )
                {
                    if ( asset.supportsFeature( feature ) == false )
                        continue;
                    SW_LOG_ERROR_ID( "RenderPipelineAsset.UnsupportedFeatureHasPass", "[%#] _listUnsupportedFeature lists %# but the pipeline has its pass - remove the declaration", sourcePath, EnumNameCache::getEnumName( feature ) );
                    ++issueCount;
                }
                return issueCount;
            }

            /**
             * @brief 4) 뷰 그래프와 프레임 그래프를 패스 서술만으로 한 번 컴파일한다 — 순환(앞 패스가 뒤 패스의 출력을 읽고 뒤 패스가 앞 패스의 출력을 읽는다)은 첫 프레임 로그가 아니라 로드 오류다.
             * @details 모든 패스를 켠 그래프다(뷰마다 꺼지는 패스는 간선을 줄일 뿐이라 켠 그래프에 없던 순환이 생기지 않는다). 접근은 실행과 같은 규칙이다 — 뷰 패스는 입력 읽기 · 출력과 깊이 첨부 쓰기
             *          (읽고 쓰는 첨부는 쓰기 하나), 프레임 패스는 `makeFramePassAccesses` 와 자원 수명 선언. 패스 종류가 스스로 거는 엔진 자원과 모듈 확장 패스는 코드의 것이라 들지 않는다
             *          (실행의 그래프 묶기가 같은 컴파일을 다시 본다). 언리얼 RDG 가 개발 빌드에서 그래프를 즉시 검증하는 자리다.
             */
            static uint32 validateGraphsCompile( const RenderPipelineAsset& asset, string_view sourcePath )
            {
                uint32                    issueCount{ 0 };
                const RenderPipelineDesc& desc = asset.getDesc();
                if ( desc._listPass.empty() == false )
                {
                    // 시험 그래프는 순서(순환 · 섞인 읽기)만 본다. 로드에는 모듈 · 확장 패스와 엔진이 채우는 자원이 없어 "아무도 쓰지 않는 읽기" 를 판정할 수 없다 —
                    // 그 판정은 모든 패스가 든 프레임 그래프의 경고(`RenderGraph.ResourceReadButNever`)가 한다. 그래서 XML 패스가 쓰지 않는 입력은 시험 그래프에 넣지 않는다(간선이 없어 순서에도 영향이 없다).
                    vector<hashed_string> listWritten;
                    vector<hashed_string> listOpened;
                    for ( const RenderGraphPassDesc& pass : desc._listPass )
                    {
                        collectOpenedAttachments( pass, listOpened );
                        listWritten.insert( listWritten.end(), listOpened.begin(), listOpened.end() );
                    }
                    RenderGraph viewGraph;
                    for ( const RenderGraphPassDesc& pass : desc._listPass )
                    {
                        vector<hashed_string> listOutput;
                        collectOpenedAttachments( pass, listOutput );
                        vector<RenderGraphResourceAccess> listAccess; // 자원마다 하나다 — 쓰기를 먼저 넣어 읽고 쓰는 첨부는 쓰기로 남는다
                        for ( const hashed_string& output : listOutput )
                        {
                            VectorUtil::addUniqueBy<&RenderGraphResourceAccess::_resource>( listAccess, RenderGraphRenderTarget{ output } );
                        }
                        for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                        {
                            if ( VectorUtil::contains( listWritten, input._attachment ) )
                                VectorUtil::addUniqueBy<&RenderGraphResourceAccess::_resource>( listAccess, RenderGraphTextureSRV{ input._attachment } );
                        }
                        (void)viewGraph.addPass( pass._name, std::move( listAccess ) ); // 이름 겹침은 앞 규칙(2-0)이 막았다
                    }
                    if ( viewGraph.compile() == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.ViewGraphDoesNotCompile", "[%#] the view graph (_listPass) does not compile - see the render graph error above (cycle or mixed reads)", sourcePath );
                        ++issueCount;
                    }
                }
                if ( desc._listFramePass.empty() == false )
                {
                    RenderGraph frameGraph;
                    for ( const RenderGraphResourceDesc& resource : desc._listResource )
                    {
                        frameGraph.declareResource( resource._name, resource._type );
                    }
                    for ( uint32 index = 0; index < static_cast<uint32>( desc._listFramePass.size() ); ++index )
                    {
                        const RenderGraphPassDesc& pass = desc._listFramePass[index];
                        (void)frameGraph.addPass( pass._name, asset.makeFramePassAccesses( pass ), RenderGraphPassExecuteFunction{}, pass._queue, index );
                    }
                    if ( frameGraph.compile() == false )
                    {
                        SW_LOG_ERROR_ID( "RenderPipelineAsset.FrameGraphDoesNotCompile", "[%#] the frame graph (_listFramePass) does not compile - see the render graph error above (cycle or mixed reads)", sourcePath );
                        ++issueCount;
                    }
                }
                return issueCount;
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
        for ( const utf8* const pType : kFeaturePassTable[feature]._arrPass )
        {
            if ( pType != nullptr && hasPass( hashed_string{ pType } ) == false )
                return false;
        }
        return true;
    }

    optional<RenderPipelineFeature> RenderPipelineAsset::findUndeclaredFeature() const
    {
        if ( _desc._shadingModel == RenderPipelineShadingModel::Custom )
            return nullopt;
        for ( const RenderPipelineFeature feature : EnumRange<RenderPipelineFeature>{} )
        {
            if ( supportsFeature( feature ) == false && isDeclaredUnsupported( feature ) == false )
                return feature;
        }
        return nullopt;
    }

    bool RenderPipelineAsset::isDeclaredUnsupported( RenderPipelineFeature feature ) const
    {
        return VectorUtil::contains( _desc._listUnsupportedFeature, feature );
    }

    const utf8* RenderPipelineAsset::findMissingMaterialPass( const vector<string>& listMaterialDefine ) const
    {
        const bool bSceneColor = ContainerUtil::containsIf( _desc._listPass, [&]( const RenderGraphPassDesc& pass )
        {
            const RenderPassTypeInfo& info = RenderPassTypeInfo::find( pass._type );
            return info.shouldDrawSceneMeshes() && info.shouldApplyViewMode() && info.shouldDrawBatchListOf( &listMaterialDefine ) &&
                   pass._resolvedMaterialFilter.shouldDraw( &listMaterialDefine );
        } );
        if ( bSceneColor == false )
            return kMissingSceneColorPass;
        for ( const RenderPassTypeInfo& info : RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType )
        {
            // 줄의 글은 표가 사는 동안(엔진이 내릴 때까지) 산다 — 돌려주는 포인터가 그 글을 가리킨다.
            const string& featureDefine = info.getDefaultMaterialFilter()._requiredDefine;
            // 장면 색 패스가 요구하는 define(포워드 전용)은 그릴 패스를 고르는 표지라 위 판정이 본다.
            const bool bSceneColorPass = featureDefine.empty() == false && info.shouldDrawSceneMeshes() && info.shouldApplyViewMode() == false;
            if ( bSceneColorPass == false || MaterialPermutation::hasDefineName( listMaterialDefine, featureDefine ) == false )
                continue;
            const bool bFeaturePass = ContainerUtil::containsIf( _desc._listPass, [&]( const RenderGraphPassDesc& pass )
            { return pass._resolvedMaterialFilter._requiredDefine == featureDefine && pass._resolvedMaterialFilter.shouldDraw( &listMaterialDefine ); } );
            if ( bFeaturePass == false )
                return featureDefine.c_str();
        }
        return nullptr;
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
        listAccess.reserve( pass._listInput.size() + pass._listOutput.size() + pass._listIndirectArgs.size() + pass._listCopySource.size() + pass._listCopyDestination.size() );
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
        appendNames( pass._listIndirectArgs, RenderGraphAccess::IndirectArgs, RenderGraphAccess::IndirectArgs );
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

    /**
     * @brief 2-0a) 뷰 패스 종류는 한 번이다 — 여러 번 둘 수 있는 종류(`RenderPassTypeInfo::isRepeatableViewPass`)만 빼고. 톤맵하는 패스 · 지터 패스 · 후처리 머티리얼 자리도 하나다(조회 표의 첫 번호를 쓴다). 프레임 패스 종류는 예외 없이 한 번이다(`FramePassTypeDuplicated`).
     * @details 실행이 종류 하나의 상태(TAA 기록 · 조명 타일 · 입자 원본 · 깊이 프리패스 표시)를 쥐고 그 종류의 첫 패스를 찾는다. 둘째 패스의 서술은 조용히 무시되거나 첫째의 상태를 덮는다.
     *          같은 것의 첫 패스 번호는 조회 표(`rebuildPassSlots`)가 이미 쥐고 있어 다시 찾지 않는다. 이 패스가 첫 패스가 아니면 앞에 있고, 오류는 둘째 패스에서 첫 패스를 가리킨다.
     */
    uint32 RenderPipelineAsset::validatePassTypesUnique( string_view sourcePath ) const
    {
        uint32 issueCount{ 0 };
        for ( size_t passIndex = 0; passIndex < _desc._listPass.size(); ++passIndex )
        {
            const RenderGraphPassDesc& pass = _desc._listPass[passIndex];
            if ( pass.usesTonemap() && passIndex != _lookup._tonemapSlot._firstIndex )
            {
                SW_LOG_ERROR_ID( "RenderPipelineAsset.PassTonemapsTwice", "[%#] pass '%#' tonemaps, and so does pass '%#' - one pass applies the tonemap (auto exposure reads it)", sourcePath, pass._name,
                                 _desc._listPass[_lookup._tonemapSlot._firstIndex]._name );
                ++issueCount;
            }
            if ( pass._bTemporalJitter != SW_FALSE && passIndex != _lookup._temporalJitterSlot._firstIndex )
            {
                SW_LOG_ERROR_ID( "RenderPipelineAsset.PassTemporalJitterTwice", "[%#] pass '%#' declares _bTemporalJitter, and so does pass '%#' - the view projection has one jitter, so one pass owns it", sourcePath, pass._name,
                                 _desc._listPass[_lookup._temporalJitterSlot._firstIndex]._name );
                ++issueCount;
            }
            const bool bTrackedLocation = RenderPassTypeInfo::find( pass._type ).hasRule( RenderPassRule::BlendableLocation ) && pass._blendableLocation < PostProcessBlendableLocation::Count;
            if ( bTrackedLocation && passIndex != _lookup._arrBlendableSlot[pass._blendableLocation]._firstIndex )
            {
                SW_LOG_ERROR_ID( "RenderPipelineAsset.PassPostMaterialLocationTwice", "[%#] passes '%#' and '%#' both take blendable location %# - one PostProcessMaterial pass per location", sourcePath,
                                 _desc._listPass[_lookup._arrBlendableSlot[pass._blendableLocation]._firstIndex]._name, pass._name, EnumNameCache::getEnumName( pass._blendableLocation ) );
                ++issueCount;
            }
            const RenderPassTypeInfo* const pType      = RenderPassTypeInfo::tryGet( pass._type );
            const bool                      bUntracked = pass._type.empty() || pType == nullptr;
            if ( bUntracked || pType->isRepeatableViewPass() )
                continue;
            const size_t firstIndex = PassLookup::getTypeSlot( _lookup._listTypeSlot, *pType )._firstIndex;
            if ( firstIndex != passIndex )
            {
                SW_LOG_ERROR_ID( "RenderPipelineAsset.PassTypeDuplicated", "[%#] pass '%#': type %# is already declared by pass '%#' - one view pass per type (only RepeatableView types of the pass type table repeat)",
                                 sourcePath, pass._name, pass._type, _desc._listPass[firstIndex]._name );
                ++issueCount;
            }
        }
        // 프레임 패스는 종류마다 한 번이다(실행이 종류마다 한 번 모든 뷰를 돈다).
        for ( size_t passIndex = 0; passIndex < _desc._listFramePass.size(); ++passIndex )
        {
            const RenderPassTypeInfo* const pType = RenderPassTypeInfo::tryGet( _desc._listFramePass[passIndex]._type );
            if ( pType == nullptr || PassLookup::getTypeSlot( _lookup._listFrameTypeSlot, *pType )._firstIndex == passIndex )
                continue;
            SW_LOG_ERROR_ID( "RenderPipelineAsset.FramePassTypeDuplicated", "[%#] frame graph '%#': the pass type is declared twice - a frame pass already covers every view", sourcePath, _desc._listFramePass[passIndex]._name );
            ++issueCount;
        }
        return issueCount;
    }

    uint32 RenderPipelineAsset::validate( string_view sourcePath )
    {
        using Internal = RenderPipelineAssetInternal;
        // 모르는 종류 이름이 있으면 여기서 끝낸다 — 아래 규칙은 종류의 줄을 읽는다.
        const uint32 unknownTypeCount = Internal::validatePassTypesKnown( _desc, sourcePath );
        if ( unknownTypeCount > 0 )
            return unknownTypeCount;
        // 종류 조회 표를 먼저 짓는다 — 검증 규칙(`validateUnsupportedFeatures`)이 `supportsFeature` 로 묻는다. 패스 목록 · 종류 · 퍼뮤테이션은 아래 해석이 바꾸지 않는다.
        rebuildPassSlots();
        // 순서가 있다 — 패스 해석(2)이 채운 `_resolved*` 를 뒤 규칙들이 읽는다.
        uint32 issueCount = Internal::validateAttachments( _desc, sourcePath );
        issueCount += Internal::validateShadingModel( *this, sourcePath );
        issueCount += Internal::validatePassNamesUnique( _desc, sourcePath );
        issueCount += validatePassTypesUnique( sourcePath );
        issueCount += Internal::validatePassPermutations( _desc, sourcePath );
        issueCount += Internal::resolveAndValidatePassAttachments( _desc, sourcePath );
        rebuildPassSlots(); // 깊이 역할 칸이 해석 값(`_resolvedDepthRole`)을 본다 — 해석 뒤에 다시 짓는다
        issueCount += Internal::validatePassMaterialFilters( _desc, sourcePath );
        issueCount += Internal::validateAttachmentHistories( _desc, sourcePath );
        issueCount += Internal::validateShadowDepthRoles( _desc, sourcePath );
        issueCount += Internal::validateShadowMomentInputs( _desc, sourcePath );
        issueCount += Internal::validatePassRenderState( _desc, sourcePath );
        issueCount += Internal::validateComputePasses( _desc, sourcePath );
        issueCount += Internal::validateRequiredCapabilities( _desc, sourcePath );
        issueCount += Internal::validateFrameGraph( _desc, sourcePath );
        issueCount += Internal::validateModuleShaderList( _desc, sourcePath );
        issueCount += Internal::validateColorOutputLimit( _desc, sourcePath );
        issueCount += Internal::validateOutputShapes( _desc, sourcePath );
        issueCount += Internal::validateMultisampleUses( _desc, sourcePath );
        issueCount += Internal::validateGeometryColorOutputs( _desc, sourcePath );
        issueCount += Internal::validateVelocityOutputs( _desc, sourcePath );
        issueCount += Internal::validateInputContracts( _desc, sourcePath );
        issueCount += Internal::validateCanvasAndSky( _desc, sourcePath );
        issueCount += Internal::validateFogVolumeExtents( _desc, sourcePath );
        issueCount += Internal::validateCloudFarExtent( _desc, sourcePath );
        issueCount += Internal::validateMinPostQuality( _desc, sourcePath );
        issueCount += Internal::validateBypassPasses( _desc, sourcePath );
        issueCount += Internal::validateOmittedPasses( _desc, sourcePath );
        issueCount += Internal::validatePostProcessMaterialPasses( _desc, sourcePath );
        issueCount += Internal::validateDecalPasses( _desc, sourcePath );
        issueCount += Internal::validateAttachmentStoreOps( _desc, sourcePath );
        issueCount += Internal::validateAmbientOcclusionNormals( _desc, sourcePath );
        issueCount += Internal::validateUnsupportedFeatures( *this, sourcePath );
        Internal::resolvePassSelection( _desc );        // 해석한 첨부 · 입력(위의 2)을 본다
        Internal::resolveRenderPassGroups( _desc );     // 해석한 첨부 · 입력(위의 2)을 본다
        Internal::resolveDiscardedAttachments( _desc ); // 묶음을 본다
        // 그래프 컴파일은 서술이 맞을 때만 본다 — 앞 규칙이 알린 결함(없는 첨부 · 겹친 이름)이 그래프 오류로 한 번 더 나오지 않게.
        if ( issueCount == 0 )
            issueCount += Internal::validateGraphsCompile( *this, sourcePath );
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
