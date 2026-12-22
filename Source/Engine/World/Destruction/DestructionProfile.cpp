#include "pch.h"

#include "Engine/World/Destruction/DestructionProfile.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/World/Character/CharacterDataReader.h"

namespace sw
{
    namespace
    {
        struct DestructionProfileInternal
        {
            static constexpr const utf8* kArrStrainAttribute[] = { "thresholds" };

            /** @brief 같은 원소가 두 번 나오면 오류입니다(뒤 것이 앞 것을 조용히 덮지 않게). */
            static bool claimElement( const XMLNode& node, CharacterDataReader& reader, uint8& inoutSeen )
            {
                if ( inoutSeen != SW_FALSE )
                {
                    reader.addError( "Destruction.ElementRepeated", node, "appears twice" );
                    return false;
                }
                inoutSeen = SW_TRUE;
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    float32 DestructionProfile::getStrainThreshold( uint32 depth ) const
    {
        SW_ASSERT( _listStrainThreshold.empty() == false && "readRoot refuses an empty threshold table" );
        return _listStrainThreshold[MathUtil::min( static_cast<size_t>( depth ), _listStrainThreshold.size() - 1 )];
    }

    bool DestructionProfile::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::fromDetachedText( xmlText, sourceName ), "DestructionProfile", *this, &DestructionProfile::readRoot );
    }

    bool DestructionProfile::loadFromAsset( const AssetID& assetID )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::fromAsset( assetID ), "DestructionProfile", *this, &DestructionProfile::readRoot );
    }

    void DestructionProfile::readRoot( const XMLNode& root, CharacterDataReader& reader )
    {
        using Internal = DestructionProfileInternal;
        (void)reader.overlayProperties( root, _root ); // 오류는 읽개의 목록에 쌓인다 — 칸 · 범위는 PROPERTY 가 정본이다
        uint8 bStrainSeen  = SW_FALSE;
        uint8 bLinkSeen    = SW_FALSE;
        uint8 bImpactSeen  = SW_FALSE;
        uint8 bDebrisSeen  = SW_FALSE;
        uint8 bNetworkSeen = SW_FALSE;
        for ( const XMLNode child : root.children() )
        {
            if ( child.isNamed( "Strain" ) )
            {
                if ( Internal::claimElement( child, reader, bStrainSeen ) == false )
                    continue;
                reader.reportUnknownAttributes( child, Internal::kArrStrainAttribute );
                const utf8* pText = child.findAttribute( "thresholds" );
                if ( pText == nullptr )
                {
                    reader.addError( "Destruction.ThresholdsMissing", child, "needs thresholds" );
                    continue;
                }
                _listStrainThreshold.clear();
                for ( const string_view token : StringUtil::split( pText, XMLReadUtil::kListSeparators, StringUtil::kSplitDropEmpty ) )
                {
                    float32 value = 0.0f;
                    if ( StringUtil::parseFloat( token, value ) == false || value <= 0.0f )
                        reader.addError( "Destruction.ThresholdInvalid", child, "threshold '%#' is not a positive number", token );
                    else
                        _listStrainThreshold.push_back( value );
                }
                if ( _listStrainThreshold.empty() )
                    reader.addError( "Destruction.ThresholdsMissing", child, "needs at least one threshold" );
            }
            else if ( child.isNamed( "Links" ) )
            {
                if ( Internal::claimElement( child, reader, bLinkSeen ) == false )
                    continue;
                (void)reader.overlayProperties( child, _link );
            }
            else if ( child.isNamed( "Impact" ) )
            {
                if ( Internal::claimElement( child, reader, bImpactSeen ) == false )
                    continue;
                (void)reader.overlayProperties( child, _impact );
            }
            else if ( child.isNamed( "Debris" ) )
            {
                if ( Internal::claimElement( child, reader, bDebrisSeen ) == false )
                    continue;
                (void)reader.overlayProperties( child, _debris );
            }
            else if ( child.isNamed( "Network" ) )
            {
                if ( Internal::claimElement( child, reader, bNetworkSeen ) == false )
                    continue;
                (void)reader.overlayProperties( child, _network );
            }
            else
            {
                reader.reportUnknownElement( child );
            }
        }
    }

    /** @brief 파괴 프로파일 데이터 파일 종류와 그 공유 캐시입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_SHARED_ASSET_CACHE( Destruction, DestructionProfile, DestructionProfile::kAssetType.withLoader( AssetTypeLoader::of<DestructionProfile>( MemoryTag::Physics ) ) );
} // namespace sw
