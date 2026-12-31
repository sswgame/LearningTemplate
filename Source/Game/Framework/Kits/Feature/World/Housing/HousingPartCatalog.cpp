#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Housing/HousingPartCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    namespace
    {
        /** @brief 소켓 검사(`validatePart`)가 축마다 받는 여유는 소켓 둘의 대각선으로 2√2 배까지 번진다. 닿는 거리에 넉넉히 더하는 몫입니다. */
        constexpr float32 kSocketReachSlack = 4.0f * MathUtil::kCoarseEpsilon;
    } // namespace

    HousingPartCatalog::HousingPartCatalog()
        : _catalog{}
        , _root{}
        , _listResident{}
        , _maxPartDiagonal{ 0.0f }
    {
    }

    bool HousingPartCatalog::addPart( const HousingPartDef& part )
    {
        if ( _catalog.tryAdd( part ).has_value() == false ) // 빈 id · 겹친 id 는 거절한다(앞 부품을 지킨다)
            return false;
        const float32 sizeX = static_cast<float32>( part._sizeX );
        const float32 sizeZ = static_cast<float32>( part._sizeZ );
        _maxPartDiagonal    = MathUtil::max( _maxPartDiagonal, MathUtil::sqrt( sizeX * sizeX + sizeZ * sizeZ ) );
        return true;
    }

    float32 HousingPartCatalog::computeSocketReach( float32 radius ) const
    {
        // 반 대각선 둘의 합은 가장 큰 대각선 하나를 넘지 않는다.
        return radius + _maxPartDiagonal * _root._cellSize + kSocketReachSlack;
    }

    void HousingPartCatalog::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        for ( const HousingPartDef& part : _catalog.getAll() )
        {
            for ( const AssetRef<PrefabAsset>* const pPrefab : { &part._prefabPath, &part._switchedOnPrefabPath } )
            {
                if ( pPrefab->empty() == false )
                    inoutListPath.push_back( pPrefab->path() );
            }
        }
    }

    const HousingPartDef* HousingPartCatalog::findReplacement( const hashed_string& removedID ) const
    {
        if ( removedID.empty() )
            return nullptr;
        return _catalog.findIf( [&removedID]( const HousingPartDef& part )
        { return part._replacedID == removedID; } );
    }

    bool HousingPartCatalog::validatePart( const HousingPartDef& part, ValidationContext& context ) const
    {
        bool bValid = true;
        if ( part._minLoadVersion > part._version )
        {
            context.addError( "HousingPartCatalog.PartInvalid", "part '%#' has minLoadVersion %# above its version %#", part._id.c_str(), part._minLoadVersion, part._version );
            bValid = false;
        }
        // 소켓은 점유 상자(회전 0) 안이다 — 밖의 소켓에 붙은 부품은 자기 칸 밖에 놓여 겹침 검사와 어긋난다.
        const float32 halfX = static_cast<float32>( part._sizeX ) * _root._cellSize * 0.5f + MathUtil::kCoarseEpsilon;
        const float32 halfZ = static_cast<float32>( part._sizeZ ) * _root._cellSize * 0.5f + MathUtil::kCoarseEpsilon;
        for ( const HousingSocketDef& socket : part._listSocket )
        {
            const float3& position = socket._position;
            const bool    bInside  = MathUtil::abs( position._x ) <= halfX && MathUtil::abs( position._z ) <= halfZ && -MathUtil::kCoarseEpsilon <= position._y &&
                                     position._y <= part._height + MathUtil::kCoarseEpsilon;
            if ( bInside == false )
            {
                context.addError( "HousingPartCatalog.PartInvalid", "part '%#' has socket '%#' at %#,%#,%# outside its %#x%# footprint and %# m height", part._id.c_str(), socket._type.c_str(),
                                  position._x, position._y, position._z, part._sizeX, part._sizeZ, part._height );
                bValid = false;
            }
        }
        // 기능마다 필수 칸이 있다 — 없으면 쓸 때 조용히 아무 일도 하지 않는 가구가 된다.
        const bool bLightIncomplete     = part._function == HousingFurnitureFunction::Light && part._switchedOnPrefabPath.empty();
        const bool bWorkbenchIncomplete = part._function == HousingFurnitureFunction::Workbench && part._station.empty();
        const bool bStorageIncomplete   = part._function == HousingFurnitureFunction::Storage && part._storageSlots == 0;
        const bool bPlacedIncomplete    = bLightIncomplete || bWorkbenchIncomplete;
        if ( bPlacedIncomplete || bStorageIncomplete )
        {
            context.addError( "HousingPartCatalog.PartInvalid", "part '%#' lacks the field its function needs (Light: prefabOn, Workbench: station, Storage: storageSlots)", part._id.c_str() );
            bValid = false;
        }
        if ( part._snapType.empty() == false )
        {
            const bool bKnownType = ContainerUtil::containsIf( getParts(), [&part]( const HousingPartDef& other )
            { return VectorUtil::containsBy<&HousingSocketDef::_type>( other._listSocket, part._snapType ); } );
            if ( bKnownType == false )
            {
                context.addError( "HousingPartCatalog.PartInvalid", "part '%#' snaps to socket type '%#', which no part of this catalog has", part._id.c_str(), part._snapType.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }

    XMLElementReadResult HousingPartCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rootDef, bRootRead] = root.readProperties<HousingPartCatalogRootDef>( context, &XMLFields::isChildReadByCaller );
        if ( bRootRead == false )
            return XMLElementReadResult::makeFailed();
        _root                                  = rootDef;
        using Element                          = XMLCatalogElement<HousingPartCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&HousingPartCatalog::loadPart>( "Part" ),
            Element::of<&HousingPartCatalog::loadResident>( "Resident" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        // 스냅 지점 · 판은 모든 부품을 읽은 뒤에 본다(앞 부품이 뒤 부품의 소켓 종류를 가리킬 수 있다). 이어받기(`replaces`)는 참조 표(`data_catalog_references.xml`)가 본다. 하나라도 틀리면 파일 전체를 거절한다 — 틀린 부품을 빼고 쓰면 그 부품의 세이브가 조용히 사라진다.
        bool bAllValid = true;
        for ( const HousingPartDef& part : getParts() )
        {
            bAllValid = validatePart( part, context ) && bAllValid;
        }
        return bAllValid ? result : XMLElementReadResult::makeFailed();
    }

    bool HousingPartCatalog::loadPart( const XMLNode& node, ValidationContext& context )
    {
        auto [part, bValid] = XMLFields::readProperties<HousingPartDef>( node, context );
        return bValid && addPart( part );
    }

    bool HousingPartCatalog::loadResident( const XMLNode& node, ValidationContext& context )
    {
        auto [resident, bValid] = XMLFields::readProperties<HousingResidentDef>( node, context );
        const bool bDuplicate   = VectorUtil::containsBy<&HousingResidentDef::_id>( _listResident, resident._id );
        if ( bDuplicate )
            context.addError( "HousingPartCatalog.ResidentDuplicate", "resident '%#' is listed twice", resident._id.c_str() );
        if ( bValid == false || bDuplicate )
            return false;
        _listResident.push_back( std::move( resident ) );
        return true;
    }

    /** @brief `HousingPartCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( HousingParts, HousingPartCatalog, SW_KIT_API, HousingPartCatalog::kAssetType.withLoader( AssetTypeLoader::of<HousingPartCatalog>( MemoryTag::Game ) ) );
} // namespace sw
