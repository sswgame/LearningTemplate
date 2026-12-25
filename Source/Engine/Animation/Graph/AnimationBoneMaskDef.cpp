#include "pch.h"

#include "Engine/Animation/Graph/AnimationBoneMaskDef.h"

#include "Core/Base/Constants.h"
#include "Core/Base/ReadResult.h"
#include "Core/Log/Logger.h"

#include "Engine/Animation/Graph/AnimationGraphParams.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Content/AssetTypeRegistrar.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AnimationBoneMaskDefInternal
        {
            /** @brief 목록 요소 하나의 항목을 읽어 덧붙입니다. 요소가 없으면 항목이 없는 것입니다. 잘못되었으면 @p context 에 오류를 적고 false 입니다. */
            [[nodiscard]] static bool readEntries( const XMLNode& listNode, bool bPropagate, ValidationContext& context, vector<AnimationBoneMaskEntry>& inoutListEntry )
            {
                if ( listNode.isValid() == false )
                    return true;
                const AnimationGraphRowShape rows{};
                const string                 rowTag = XMLFields::getFieldAttributeName( rows, rows._entry );
                bool                         bValid = true;
                size_t                       itemCount{ 0 };
                for ( const XMLNode entryNode : listNode.children() )
                {
                    const size_t index = itemCount++;
                    if ( entryNode.isNamed( rowTag.c_str() ) == false )
                    {
                        context.addError( "AnimationBoneMask.BoneMaskItemNot", "bone mask '%#' item %# is not an <%#> element", listNode.getName(), index, rowTag );
                        bValid = false;
                        continue;
                    }
                    auto [params, bParamsRead] = XMLFields::readProperties<AnimationBoneMaskEntryParams>( entryNode, context );
                    if ( bParamsRead == false || entryNode.reportUnknownChildren( nullptr, 0, context ) == false )
                    {
                        bValid = false;
                        continue;
                    }
                    if ( params._bone.empty() )
                    {
                        context.addError( "AnimationBoneMask.BoneMaskItemNo", "bone mask '%#' item %# has an empty 'bone'", listNode.getName(), index );
                        bValid = false;
                        continue;
                    }
                    AnimationBoneMaskEntry entry{};
                    entry._bone       = params._bone;
                    entry._weight     = params._weight;
                    entry._bPropagate = bPropagate ? SW_TRUE : SW_FALSE;
                    inoutListEntry.push_back( entry );
                }
                return bValid;
            }
        };
    } // namespace

    bool AnimationBoneMaskDef::parseObject( const XMLNode& element, ValidationContext& context )
    {
        _listEntry.clear();
        if ( element.isValid() == false )
        {
            context.addError( "AnimationBoneMask.BoneMaskMustElement", "bone mask must be an element" );
            return false;
        }
        // 알려진 이름은 목록 둘뿐이다. 그래프 안에 적을 때는 `name` · `file` 속성이 더해진다(`AnimationGraphAsset`) — 그 이름은 부르는 쪽이 이미 걸렀다.
        if ( XMLFields::hasOnlyFieldChildren<AnimationBoneMaskRootParams>( element, context ) == false )
            return false;
        const AnimationBoneMaskRootParams shape{};
        const bool                        bRootsValid = AnimationBoneMaskDefInternal::readEntries( XMLFields::findFieldChild( element, shape, shape._roots ), true, context, _listEntry );
        const bool                        bBonesValid = AnimationBoneMaskDefInternal::readEntries( XMLFields::findFieldChild( element, shape, shape._bones ), false, context, _listEntry );
        if ( bRootsValid == false || bBonesValid == false )
            return false;
        if ( _listEntry.empty() )
        {
            context.addError( "AnimationBoneMask.BoneMaskNeitherRoots", "bone mask has neither 'roots' nor 'bones'" );
            return false;
        }
        return true;
    }

    bool AnimationBoneMaskDef::loadFromAsset( const AssetID& assetID )
    {
        // 새 값에 읽고 성공할 때만 옮긴다 — 다시 읽기가 실패해도 지금 마스크가 남는다
        return StagedRead::into( *this, [&]( AnimationBoneMaskDef& staged )
        {
            staged._name           = _name; // 그래프가 적은 이름이다. 파일에는 없다
            const string_view path = assetID.view();
            ValidationContext context( path );
            XMLDocument       doc;
            if ( path.empty() || doc.loadAsset( assetID ) == false )
            {
                context.addError( "AnimationBoneMask.BoneMaskFileCould", "the bone mask file could not be read" );
                return context.report();
            }
            const XMLNode root   = doc.getRoot( "AnimationBoneMaskDef" );
            const bool    bShape = root.isValid() && XMLFields::readProperties<AnimationBoneMaskRootParams>( root, context )._bValid;
            if ( bShape == false )
            {
                context.addError( "AnimationBoneMask.BoneMaskFileMust", "the bone mask file must be an <AnimationBoneMaskDef> element" );
                return context.report();
            }
            const bool bParsed = staged.parseObject( root, context );
            if ( context.report() == false || bParsed == false )
                return false;
            staged._filePath = string{ path };
            return true;
        } );
    }

    void AnimationBoneMaskDef::writeObject( const XMLNode& element ) const
    {
        const AnimationBoneMaskRootParams shape{};
        const AnimationGraphRowShape      rows{};
        for ( uint32 listIndex = 0; listIndex < 2; ++listIndex )
        {
            const uint8 bPropagate = listIndex == 0 ? SW_TRUE : SW_FALSE;
            bool        bAny       = false;
            for ( const AnimationBoneMaskEntry& entry : _listEntry )
            {
                bAny = bAny || entry._bPropagate == bPropagate;
            }
            if ( bAny == false )
                continue;
            const XMLNode listNode = XMLFields::appendFieldChild( element, shape, bPropagate == SW_TRUE ? shape._roots : shape._bones );
            for ( const AnimationBoneMaskEntry& entry : _listEntry )
            {
                if ( entry._bPropagate != bPropagate )
                    continue;
                AnimationBoneMaskEntryParams params;
                params._bone   = entry._bone;
                params._weight = entry._weight;
                XMLFields::writeProperties( XMLFields::appendFieldChild( listNode, rows, rows._entry ), params );
            }
        }
    }

    bool AnimationBoneMaskDef::computeBoneWeights( const Skeleton& skeleton, vector<float32>& outListWeight ) const
    {
        const uint32 boneCount = skeleton.getBoneCount();
        outListWeight.assign( boneCount, 0.0f );
        // 본마다 그 본에서 시작하는 root 의 가중치다(-1 은 root 가 아님).
        vector<float32>          listRootWeight( boneCount, -1.0f );
        vector<optional<uint32>> listSingleBone( _listEntry.size() ); // 퍼뜨리지 않는 항목의 본(퍼뜨리는 항목은 없음)
        for ( size_t entryIndex = 0; entryIndex < _listEntry.size(); ++entryIndex )
        {
            const AnimationBoneMaskEntry& entry     = _listEntry[entryIndex];
            const optional<uint32>        boneIndex = skeleton.findBoneIndex( entry._bone );
            if ( boneIndex.has_value() == false )
            {
                SW_LOG_ERROR_ID( "AnimationBoneMask.BoneMaskNamesBone", "Bone mask '%#' names bone '%#' that is not in the skeleton", _name.c_str(), entry._bone.c_str() );
                outListWeight.assign( boneCount, 0.0f );
                return false;
            }
            if ( entry._bPropagate == SW_TRUE )
                listRootWeight[*boneIndex] = entry._weight;
            else
                listSingleBone[entryIndex] = boneIndex;
        }
        // 부모가 자식보다 앞이므로 한 번 훑으면 root 의 값이 자손에 퍼진다(가까운 root 가 이긴다).
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const int32 parentIndex = skeleton.getBone( boneIndex )._parentIndex;
            if ( listRootWeight[boneIndex] >= 0.0f )
                outListWeight[boneIndex] = listRootWeight[boneIndex];
            else if ( parentIndex >= 0 )
                outListWeight[boneIndex] = outListWeight[static_cast<uint32>( parentIndex )];
        }
        for ( size_t entryIndex = 0; entryIndex < _listEntry.size(); ++entryIndex )
        {
            if ( listSingleBone[entryIndex].has_value() )
                outListWeight[*listSingleBone[entryIndex]] = _listEntry[entryIndex]._weight;
        }
        return true;
    }

    SW_ASSET_TYPE( AnimationBoneMaskDef, AnimationBoneMaskDef::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<AnimationBoneMaskDef>( MemoryTag::Animation ) ) );
} // namespace sw
