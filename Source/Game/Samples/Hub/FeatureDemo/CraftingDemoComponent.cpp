#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/CraftingDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/GameCommandCall.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct CraftingDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDCR" };
        };
    } // namespace

    CraftingDemoComponent::CraftingDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pRecipes{}
        , _crafter{}
    {
    }

    CraftingDemoComponent::~CraftingDemoComponent() = default;

    bool CraftingDemoComponent::startGame()
    {
        if ( loadRequired( _recipePath, _pRecipes ) == false )
            return false;
        _crafter.emplace( *_pRecipes );
        _level = _startLevel;
        return true;
    }

    CharacterEquipmentComponent* CraftingDemoComponent::findCharacter() const
    {
        GameObjectManager* const pManager = findMutableManager();
        return pManager != nullptr ? CharacterEquipmentComponent::findStarted( *pManager, _characterName ) : nullptr;
    }

    template <typename... TArgs>
    optional<CraftResult> CraftingDemoComponent::submitCommand( string_view function, const TArgs&... args )
    {
        BitWriter  bytes;
        const bool bNoTarget = findCharacter() == nullptr;
        if ( bNoTarget || GameCommandCall::write( bytes, function, args... ) == false )
            return nullopt;
        optional<CraftResult> result = nullopt;
        // 라이브도 적은 바이트를 되읽어 부른다 — 기록이 싣는 것과 재생이 부르는 것이 같은 길이다.
        (void)ControlSystem::acceptCommand( getOwner(), bytes, [this, &bytes, &result]( const AcceptedGameCommand& accepted )
        {
            BitReader reader( bytes.getBytes().data(), bytes.getByteCount() );
            result = runRecordedCommand( reader, accepted );
        } );
        return result;
    }

    optional<CraftResult> CraftingDemoComponent::runRecordedCommand( BitReader& reader, const AcceptedGameCommand& accepted )
    {
        CharacterEquipmentComponent* const pCharacter = findCharacter();
        const TypeInfo* const              pType      = getCachedTypeInfo();
        Inventory* const                   pBag       = pCharacter != nullptr ? pCharacter->getMutableBag( accepted ) : nullptr;
        if ( pBag == nullptr || pType == nullptr )
            return nullopt;
        _pCommandBag = pBag;
        // 컴포넌트는 기반이 하나라 기반 주소가 객체 주소다(반사 호출기는 `void*` 를 그 형식으로 읽는다).
        const optional<CraftResult> result = GameCommandCall::invoke<CraftResult>( reader, *pType, this );
        _pCommandBag                       = nullptr;
        _queueCount                        = static_cast<int32>( requireCrafter().getQueue().size() );
        return result;
    }

    optional<CraftResult> CraftingDemoComponent::enqueue( const hashed_string& recipeID, int32 count )
    {
        if ( _pCommandBag == nullptr )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, recipeID.view(), count );
        const CraftResult enqueued = requireCrafter().enqueue( recipeID, *_pCommandBag, _station, _level, count );
        _lastResult                = hashed_string( EnumNameCache::getEnumName( enqueued ) );
        return enqueued;
    }

    optional<CraftResult> CraftingDemoComponent::cancel( int32 index )
    {
        if ( _pCommandBag == nullptr )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, index );
        if ( index < 0 || requireCrafter().cancel( static_cast<size_t>( index ), *_pCommandBag ) == false )
            return nullopt;
        return CraftResult::Ok;
    }

    void CraftingDemoComponent::receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted )
    {
        if ( runRecordedCommand( reader, accepted ).has_value() == false )
            SW_LOG_ERROR_ID( "CraftingDemo.RecordedCommandSkipped", "A recorded crafting command could not be replayed (broken bytes, no started character '%#', or the cancel failed)", _characterName.c_str() );
    }

    void CraftingDemoComponent::updateGame( GameSeconds frameTime )
    {
        const float32                deltaTime  = frameTime.count();
        CharacterEquipmentComponent* pCharacter = findCharacter();
        IItemCollector*              pReceiver  = pCharacter != nullptr ? pCharacter->getOwner().findInterface<IItemCollector>() : nullptr;
        if ( pReceiver == nullptr )
            return;
        vector<hashed_string> finishedList;
        Crafter&              crafter = requireCrafter();
        crafter.update( deltaTime, pCharacter->requireBag(), *pReceiver, finishedList );
        _finishedCount += static_cast<int32>( finishedList.size() );
        _queueCount = static_cast<int32>( crafter.getQueue().size() );
    }

    void CraftingDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( CraftingDemoComponentInternal::kStateFormat );
        (void)io.optionalValue( _crafter, [this]() -> optional<Crafter>
        {
            if ( _pRecipes == nullptr )
                return nullopt; // 조합표 없이 연 상태는 읽지 않는다
            return Crafter{ *_pRecipes };
        } ); // 실패는 아카이브에 남는다
    }
} // namespace sw
