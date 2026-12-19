#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardBattle.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct CardBattleInternal
        {
            /** @brief 공격 @p amount 를 방어 @p block 이 먼저 받고 남은 만큼 @p hp 를 깎습니다. */
            static void takeDamage( int32& block, int32& hp, int32 amount )
            {
                const int32 absorbed = MathUtil::min( block, amount );
                block -= absorbed;
                DepletingValue::take( hp, amount - absorbed );
            }

            /** @brief 원소의 쉼표 목록 속성 @p pAttribute(`종류:양`)를 읽습니다. 읽을 수 없는 칸이 있으면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool readEffects( const XMLNode& node, const utf8* pAttribute, const hashed_string& id, ValidationContext& context, vector<CardBattleEffect>& outListEffect )
            {
                bool bValid = true;
                XMLReadUtil::forEachNamedNumber( node.getAttributeText( pAttribute ), 0, XMLReadUtil::MissingValue::Reject,
                                                 [&]( string_view token, string_view kindName, int32 amount, bool bAmount )
                {
                    CardBattleEffect                     effect;
                    const optional<CardBattleEffectKind> kind  = tryParseEnum<CardBattleEffectKind>( kindName );
                    const bool                           bKind = kind.has_value();
                    effect._kind                               = kind.value_or( effect._kind ); // 읽지 못하면 아래에서 오류로 버린다
                    effect._amount                             = amount;
                    // 이 목록은 칸 읽기(readProperties)를 거치지 않으므로 `_amount` 의 `PROPERTY( Min )` 을 여기서 본다. 음수 공격은 상대 방어를 채운다.
                    const bool bParsed = bKind && bAmount;
                    if ( bParsed && ConfigRangeUtil::describeRangeErrors( effect ).empty() )
                    {
                        outListEffect.push_back( effect );
                    }
                    else
                    {
                        context.addError( "CardBattle.CardUnreadableEffect", "'%#' has an unreadable or out-of-range effect '%#'", id.c_str(), token );
                        bValid = false;
                    }
                } );
                return bValid;
            }

            /** @brief 더미 넷이 덱(@p cardCount 장)을 빠짐없이 한 장씩 나눠 가지는지 반환합니다. 전투 중에 카드는 더미 사이를 옮겨 다닐 뿐 늘거나 줄지 않습니다. */
            [[nodiscard]] static bool isPileSetExactlyDeck( const vector<const CardPile*>& listPile, size_t cardCount )
            {
                size_t heldCount = 0;
                for ( const CardPile* pPile : listPile )
                {
                    heldCount += static_cast<size_t>( pPile->getCount() );
                }
                // 카드 번호는 `findCardDef` 가 찾는 덱 index 이고 무늬와 숫자는 쓰지 않는다(`initialize` 가 0 으로 둔다).
                const auto isDeckCard = [cardCount]( const Card& card )
                { return card._id < cardCount && card._suit == 0 && card._rank == 0; };
                return heldCount == cardCount && CardPile::isPileSetValid( listPile, isDeckCard );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    CardBattleCatalog::CardBattleCatalog()
        : _deckCatalog{}
        , _enemyCatalog{}
    {
    }

    XMLElementReadResult CardBattleCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 틀린 카드는 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<CardBattleCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CardBattleCatalog::loadCard>( "Card" ),
            Element::of<&CardBattleCatalog::_deckCatalog>( "Deck" ).uncounted(),
            Element::of<&CardBattleCatalog::loadEnemy>( "Enemy" ).uncounted(),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool CardBattleCatalog::loadCard( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bRead]   = XMLFields::readProperties<CardBattleCardDef>( node, context );
        const bool bEffects = CardBattleInternal::readEffects( node, "effects", def._id, context, def._listEffect );
        return bRead && bEffects && GameDataXML::addUnique( def, context, *this );
    }

    bool CardBattleCatalog::loadEnemy( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bRead]   = XMLFields::readProperties<CardBattleEnemyDef>( node, context );
        const bool bIntents = CardBattleInternal::readEffects( node, "intents", def._id, context, def._listIntent );
        return bRead && bIntents && GameDataXML::addUnique( def, context, _enemyCatalog );
    }

    CardBattle::CardBattle()
        : _listDefIndex{}
        , _settings{}
        , _pCatalog{ nullptr }
    {
    }

    bool CardBattle::initialize( const CardBattleCatalog& catalog, const CardBattleRules& settings, const vector<hashed_string>& listDeckCardID,
                                 const CardBattleEnemy& enemy, uint32 seed )
    {
        _pCatalog = &catalog;
        _settings = settings;
        _enemy    = enemy;
        _random   = GameRandom( seed );
        _listDefIndex.clear();
        _drawPile.clear();
        _hand.clear();
        _discardPile.clear();
        _exhaustPile.clear();
        _playerHP    = settings._playerHP;
        _playerBlock = 0;
        _turn        = 0;
        for ( const hashed_string& cardID : listDeckCardID )
        {
            const optional<int32> defIndex = catalog.findIndex( cardID );
            if ( defIndex.has_value() == false )
            {
                SW_LOG_ERROR_ID( "CardBattle.UnknownCard", "CardBattle: refused to open - the deck names card '%#' which is not in the catalog", cardID.c_str() );
                _listDefIndex.clear();
                _drawPile.clear();
                return false;
            }
            _drawPile.push( Card{ static_cast<uint16>( _listDefIndex.size() ), 0, 0 } );
            _listDefIndex.push_back( *defIndex );
        }
        if ( _drawPile.isEmpty() )
            return false;
        _drawPile.shuffle( _random );
        _phase = MatchResult::Ongoing;
        startTurn();
        return true;
    }

    const CardBattleCardDef* CardBattle::findCardDef( const Card& card ) const
    {
        if ( _pCatalog == nullptr || card._id >= _listDefIndex.size() )
            return nullptr;
        return &_pCatalog->getAt( static_cast<size_t>( _listDefIndex[card._id] ) );
    }

    void CardBattle::startTurn()
    {
        ++_turn;
        _playerBlock = 0;
        _energy      = _settings._energyPerTurn;
        drawCards( _settings._drawPerTurn );
    }

    void CardBattle::drawCards( int32 count )
    {
        for ( int32 drawn = 0; drawn < count; ++drawn )
        {
            if ( _drawPile.isEmpty() )
            {
                // 버린 더미를 섞어 다시 뽑을 더미로 쓴다.
                (void)_discardPile.drawInto( _drawPile, _discardPile.getCount() );
                _drawPile.shuffle( _random );
            }
            Card card;
            if ( _drawPile.draw( card ) == false )
                return;
            if ( _hand.getCount() >= _settings._handLimit )
                _discardPile.push( card );
            else
                _hand.push( card );
        }
    }

    void CardBattle::applyEffect( const CardBattleEffect& effect )
    {
        switch ( effect._kind )
        {
            case CardBattleEffectKind::Damage:
            {
                CardBattleInternal::takeDamage( _enemy._block, _enemy._hp, effect._amount );
                break;
            }
            case CardBattleEffectKind::Block:
            {
                _playerBlock += effect._amount;
                break;
            }
            case CardBattleEffectKind::Draw:
            {
                drawCards( effect._amount );
                break;
            }
            case CardBattleEffectKind::Energy:
            {
                _energy += effect._amount;
                break;
            }
        }
    }

    bool CardBattle::canPlay( int32 handIndex ) const
    {
        const bool bCardInHand = _phase == MatchResult::Ongoing && 0 <= handIndex && handIndex < _hand.getCount();
        if ( bCardInHand == false )
            return false;
        const CardBattleCardDef* pDef = findCardDef( _hand.getAt( handIndex ) );
        return pDef != nullptr && pDef->_cost <= _energy;
    }

    bool CardBattle::playCard( int32 handIndex )
    {
        if ( canPlay( handIndex ) == false )
            return false;
        const CardBattleCardDef* pDef = findCardDef( _hand.getAt( handIndex ) );
        _energy -= pDef->_cost;
        // 효과(뽑기)가 손을 바꾸기 전에 낸 패를 손에서 뺀다.
        const Card card = _hand.removeAt( handIndex );
        for ( const CardBattleEffect& effect : pDef->_listEffect )
        {
            applyEffect( effect );
        }
        if ( pDef->_bExhaust )
            _exhaustPile.push( card );
        else
            _discardPile.push( card );
        if ( _enemy._hp <= 0 )
            _phase = MatchResult::Win;
        return true;
    }

    void CardBattle::endTurn()
    {
        if ( _phase != MatchResult::Ongoing )
            return;
        (void)_hand.drawInto( _discardPile, _hand.getCount() );
        // 적 차례에서는 방어가 적 차례 시작에 사라진다.
        _enemy._block                   = 0;
        const CardBattleEffect* pIntent = _enemy.findIntent();
        if ( pIntent != nullptr )
        {
            const CardBattleEffect intent = *pIntent;
            ++_enemy._intentIndex;
            if ( intent._kind == CardBattleEffectKind::Damage )
                CardBattleInternal::takeDamage( _playerBlock, _playerHP, intent._amount );
            else if ( intent._kind == CardBattleEffectKind::Block )
                _enemy._block += intent._amount;
        }
        if ( _playerHP <= 0 )
        {
            _phase = MatchResult::Lose;
            return;
        }
        startTurn();
    }

    void CardBattle::serializeState( StateIO& io )
    {
        if ( io.check( _pCatalog != nullptr ) == false )
            return;
        io.reflected( *this ); // 적(의도 · 체력 · 방어) · 플레이어 체력 · 방어 · 기력 · 턴 · 단계 · 더미 넷 · 난수 — 바닥은 칸의 `PROPERTY( Min )`
        // 카드마다 정의 id 이름(4) 이상
        io.list( _listDefIndex, 4, [&]( int32& defIndex )
        {
            hashed_string defID = io.isWriting() ? _pCatalog->getAt( static_cast<size_t>( defIndex ) )._id : hashed_string{};
            io.value( defID );
            if ( io.isReading() )
            {
                const optional<int32> found = _pCatalog->findIndex( defID );
                if ( io.check( found.has_value() ) )
                    defIndex = *found;
            }
        } );
        if ( io.isWriting() || io.isOk() == false )
            return;
        io.check( _playerHP <= _settings._playerHP ); // 상한은 설정이 정한다
        // 끝난 판은 끝난 이유가 값에 남는다(이긴 적 없는데 이겼다고 적은 바이트를 받지 않는다).
        io.check( ( _phase != MatchResult::Win || _enemy._hp == 0 ) && ( _phase != MatchResult::Lose || _playerHP == 0 ) );
        io.check( _hand.getCount() <= _settings._handLimit && CardBattleInternal::isPileSetExactlyDeck( { &_drawPile, &_hand, &_discardPile, &_exhaustPile }, _listDefIndex.size() ) );
    }

} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<CardBattleCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( CardBattleCatalog, CardBattleCatalog, SW_KIT_API, CardBattleCatalog::kAssetType.withLoader( AssetTypeLoader::of<CardBattleCatalog>( MemoryTag::Game ) ) );
} // namespace sw
