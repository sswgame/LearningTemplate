#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorRules.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    AsymmetricHorrorRulesCatalog::AsymmetricHorrorRulesCatalog()
        : _rules{}
        , _judge{}
        , _catalogKiller{}
        , _categoryCap{}
    {
    }

    const AsymmetricHorrorScoreRule* AsymmetricHorrorRulesCatalog::findScoreRule( AsymmetricHorrorScoreAction action ) const
    {
        return VectorUtil::findBy<&AsymmetricHorrorScoreRule::_action>( _rules._listScoreRule, action );
    }

    bool AsymmetricHorrorRulesCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 이름 · 깨진 값은 파일째 거절하는 오류다.
        auto [rules, bValid] = root.readProperties<AsymmetricHorrorRules>( context );
        for ( const AsymmetricHorrorKillerDef& killer : rules._listKiller )
        {
            bValid = GameDataXML::addUnique( killer, context, _catalogKiller ) && bValid;
        }
        if ( rules._listKiller.empty() )
        {
            context.addError( "AsymmetricHorrorRulesCatalog.WithoutKiller", "<Killer> 가 없습니다 - 살인마 없이는 판을 열 수 없습니다" );
            bValid = false;
        }
        for ( const AsymmetricHorrorScoreCategoryDef& category : rules._listCategory )
        {
            if ( _categoryCap.findValue( category._id ).has_value() )
            {
                context.addError( "AsymmetricHorrorRulesCatalog.DuplicateCategory", "category '%#' is defined twice", category._id.c_str() );
                bValid = false;
            }
            _categoryCap.setValue( category._id, category._cap );
        }
        // 찾기는 앞의 규칙을 돌려주므로, 겹친 뒤 규칙은 말없이 쓰이지 않는다.
        const auto* pRepeated = VectorUtil::findDuplicateBy<&AsymmetricHorrorScoreRule::_action>( rules._listScoreRule );
        if ( pRepeated != nullptr )
        {
            context.addError( "AsymmetricHorrorRulesCatalog.DuplicateScoreRule", "score of action '%#' is defined twice", EnumNameCache::getEnumName( pRepeated->_action ) );
            bValid = false;
        }
        vector<TimingWindow> listWindow;
        for ( const AsymmetricHorrorSkillCheckWindowDef& window : rules._skillCheck._listWindow )
        {
            listWindow.push_back( window );
            if ( window._bonus.has_value() )
                rules._skillCheck._bonus.setValue( window._grade, *window._bonus );
        }
        _judge.setWindows( listWindow );
        _rules = std::move( rules );
        return bValid;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<AsymmetricHorrorRulesCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( AsymmetricHorrorRulesCatalog, AsymmetricHorrorRulesCatalog, SW_KIT_API, AsymmetricHorrorRulesCatalog::kAssetType.withLoader( AssetTypeLoader::of<AsymmetricHorrorRulesCatalog>( MemoryTag::Game ) ) );
} // namespace sw
