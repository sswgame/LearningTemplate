#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 루트 원소 이름입니다. */
        constexpr const utf8* kMinigameRootName = "Minigame";
    } // namespace

    bool MinigameDef::loadFromAsset( const AssetID& assetID, MinigameDef& outDefinition )
    {
        return GameDataXML::loadFromAsset( outDefinition, &MinigameDef::loadRoot, assetID, kMinigameRootName );
    }

    bool MinigameDef::loadFromDetachedText( string_view xmlText, string_view sourceName, MinigameDef& outDefinition )
    {
        return GameDataXML::loadFromDetachedText( outDefinition, &MinigameDef::loadRoot, xmlText, sourceName, kMinigameRootName );
    }

    bool MinigameDef::insertPortal( vector<MinigameDef>& inoutListPortal, MinigameDef definition )
    {
        size_t index = 0;
        while ( index < inoutListPortal.size() && inoutListPortal[index]._portalSlot < definition._portalSlot )
        {
            ++index;
        }
        if ( index < inoutListPortal.size() && inoutListPortal[index]._portalSlot == definition._portalSlot )
        {
            SW_LOG_ERROR_ID( "MinigameDef.PortalSlotTaken", "Minigame '%#': portalSlot %# is already taken by '%#' - pick a free slot, this entrance is not built", definition._name.c_str(),
                             definition._portalSlot, inoutListPortal[index]._name.c_str() );
            return false;
        }
        inoutListPortal.insert( inoutListPortal.begin() + static_cast<ptrdiff_t>( index ), std::move( definition ) );
        return true;
    }

    bool MinigameDef::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 루트 속성은 스키마(빠진 필수 · 모르는 속성 · 깨진 값은 오류)다. 자식 원소는 없다 — 적힌 것은 모두 오타로 알린다.
        const bool bValid   = root.overlayProperties( *this, context );
        const bool bNoChild = root.getRawNode().reportUnknownChildren( nullptr, 0, context );
        return bNoChild && bValid;
    }

    bool MinigameDef::validate( const GameFeatureSubsystem& features, string_view sourceName ) const
    {
        bool bValid = true;
        for ( const hashed_string& feature : _listFeature )
        {
            if ( features.findFeature( feature.view() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "MinigameDef.UnknownFeature", "%#: game feature '%#' is not registered (SW_GAME_FEATURE) - check the name or the kit module", sourceName, feature.c_str() );
            bValid = false;
        }
        // 같은 이름을 두 번 켜면 같은 서비스를 두 번 걸어 둘째가 진다 — 읽을 때 막는다.
        for ( const vector<hashed_string>* pList : { &_listFeature, &_listInputContext, &_listCatalog } )
        {
            const hashed_string* pDuplicate = VectorUtil::findDuplicate( *pList );
            if ( pDuplicate == nullptr )
                continue;
            SW_LOG_ERROR_ID( "MinigameDef.DuplicateName", "%#: '%#' is listed twice", sourceName, pDuplicate->c_str() );
            bValid = false;
        }
        // 매치형 칸은 한 벌이다 — 배정만 있고 결과를 낼 곳이 없거나, 결과만 있고 배정이 없는 정의는 어느 쪽도 돌지 않는다. 매치는 서버의 판이라 세이브로 되살리지 않는다.
        const bool bMatchAny = isMatch() || _roomMode.empty() == false || _matchBoard.empty() == false || _matchScore.empty() == false;
        const bool bMatchAll = isMatch() && _matchBoard.empty() == false && _matchScore.empty() == false && _entry == MinigameEntry::SceneSwitch && _bSaveAllowed == false;
        if ( bMatchAny && bMatchAll == false )
        {
            SW_LOG_ERROR_ID( "MinigameDef.MatchIncomplete", "%#: a match minigame needs matchMode, matchBoard and matchScore together, entry=\"SceneSwitch\" and saveAllowed=\"false\"", sourceName );
            bValid = false;
        }
        if ( _map.isSet() == false || AssetIO::hasAsset( AssetID{ _map.get() } ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameDef.MapMissing", "%#: map '%#' does not exist", sourceName, _map.isSet() ? _map.c_str() : "" );
            bValid = false;
        }
        for ( const DataPath& document : _listUI )
        {
            if ( document.isSet() && AssetIO::hasAsset( AssetID{ document.get() } ) )
                continue;
            SW_LOG_ERROR_ID( "MinigameDef.UIMissing", "%#: UI document '%#' does not exist", sourceName, document.isSet() ? document.c_str() : "" );
            bValid = false;
        }
        return bValid;
    }

    bool MinigameDef::validateInputLayers( const InputMap& inputMap, string_view sourceName ) const
    {
        if ( inputMap.canStackLayers( _listInputContext, sourceName ) )
            return true;
        SW_LOG_ERROR_ID( "MinigameDef.InputContextsConflict", "%#: the input contexts cannot be on together - a virtual cursor layer and a layer that binds the same stick or buttons (listed above)", sourceName );
        return false;
    }

    /** 정의는 공유 캐시의 한 벌이다 — 파일이 바뀌면 다시 읽기가 새 판을 넣는다(언리얼 `UPrimaryDataAsset` 을 에셋 매니저가 한 번 올려 두는 자리). */
    SW_MODULE_SHARED_ASSET_CACHE( MinigameDef, MinigameDef, SW_GAME_API,
                                  MinigameDef::kAssetType.withLoader( AssetTypeLoader::with<MinigameDef, &MinigameDef::loadFromAsset>( MemoryTag::Game ) ) );
} // namespace sw
