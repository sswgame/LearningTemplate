#include "pch.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/SpawnedChildRegistry.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct ComponentStateCodecInternal
        {
            /** @brief 파생 몸 상태 기록이 형식 이름 칸에 두는 값입니다. 형식 이름에 쓰지 않는 글자로 시작해 코덱 이름과 겹치지 않는다. */
            static constexpr string_view kDerivedBodiesName = "#DerivedBodies";
            /** @brief 몸 하나의 최소 바이트입니다(열쇠 + 바이트 개수). */
            static constexpr uint32 kMinDerivedBodyBytes = sizeof( uint64 ) + sizeof( uint32 );

            /** @brief @p pComponent 가 @p codec 의 형식(또는 파생)이면 true 입니다. */
            static bool matchesCodec( const Component* pComponent, const ComponentStateCodec& codec )
            {
                const TypeInfo* const pType = pComponent != nullptr && pComponent->isPendingDestroy() == false ? pComponent->getTypeInfo() : nullptr;
                return pType != nullptr && pType->isDerivedFrom( codec._pGetType() );
            }

            /**
             * @brief @p spawner 가 세운 몸들의 상태를 열쇠 차례로 모읍니다. 열쇠가 겹친 몸은 짝이 정해지지 않아 빼고 경고합니다.
             * @details 읽고 아직 입히지 않은 상태가 같은 열쇠의 산 몸을 이긴다. 그 산 몸은 다시 세우기 전의 앞 판 몸이거나, 상태를 입히기 전의 새 몸이다.
             * @return 몸 하나라도 상태를 못 떴으면 false 입니다(몸을 빼고 이어 가면 주인의 상태가 몸 없이 실린다). 그때 @p outListBody 는 쓸 수 없다.
             */
            [[nodiscard]] static bool collectDerivedBodies( const GameObjectManager& manager, const Component& spawner, vector<SpawnedChildState>& outListBody, vector<uint64>* pListObjectIDRecord )
            {
                outListBody.clear();
                manager.getSpawnedChildren().collectRestoredStates( spawner.getHandle(), outListBody );
                const size_t               restoredCount = outListBody.size();
                vector<SpawnedChildRecord> listRecord;
                manager.getSpawnedChildren().collectOf( spawner.getHandle(), listRecord );
                for ( const SpawnedChildRecord& record : listRecord )
                {
                    bool bRestored = false;
                    for ( size_t index = 0; index < restoredCount; ++index )
                    {
                        bRestored = bRestored || outListBody[index]._key == record._key;
                    }
                    const GameObject* const pBody = bRestored ? nullptr : manager.resolveGameObject( record._object );
                    if ( pBody == nullptr )
                        continue;
                    SpawnedChildState body;
                    body._key = record._key;
                    if ( ComponentStateCodec::captureObject( *pBody, body._bytes, pListObjectIDRecord ) == false )
                        return false;
                    if ( body._bytes.empty() == false )
                        outListBody.push_back( std::move( body ) ); // 코덱 상태가 없는 모습(효과 · 표시)은 실을 것이 없다
                }
                VectorUtil::sort( outListBody, []( const SpawnedChildState& lhs, const SpawnedChildState& rhs )
                { return lhs._key < rhs._key; } );
                size_t keptCount = 0;
                for ( size_t index = 0; index < outListBody.size(); )
                {
                    size_t sharedEnd = index + 1;
                    while ( sharedEnd < outListBody.size() && outListBody[sharedEnd]._key == outListBody[index]._key )
                    {
                        ++sharedEnd;
                    }
                    if ( sharedEnd - index == 1 )
                    {
                        if ( keptCount != index )
                            outListBody[keptCount] = std::move( outListBody[index] );
                        ++keptCount;
                    }
                    else
                    {
                        SW_LOG_WARNING_ID( "ComponentStateCodec.DerivedBodyKeyShared", "%# on '%#': %# spawned bodies share the order key %# - their state is not carried (give each body its own key)",
                                           spawner.getTypeName().c_str(), spawner.getOwnerName().c_str(), static_cast<uint32>( sharedEnd - index ), outListBody[index]._key.getValue() );
                    }
                    index = sharedEnd;
                }
                outListBody.resize( keptCount );
                return true;
            }

            /** @brief 몸 목록 @p listBody 를 기록 하나의 바이트로 씁니다(개수, 그리고 몸마다 열쇠 · 바이트). 길이 한도를 넘어 아카이브가 오류면 잘린 바이트를 내지 않고 false 입니다. */
            [[nodiscard]] static bool writeDerivedBodies( const vector<SpawnedChildState>& listBody, vector<uint8>& outBytes )
            {
                Archive arch;
                arch << static_cast<uint32>( listBody.size() );
                for ( const SpawnedChildState& body : listBody )
                {
                    arch << body._key.getValue() << body._bytes;
                }
                if ( arch.isError() )
                    return false;
                arch.writeData( outBytes );
                return true;
            }

            /** @brief `writeDerivedBodies` 의 바이트를 읽습니다. 잘렸거나 열쇠가 오름차순이 아니면(쓰기는 겹치지 않게 차례로 놓는다) false 입니다. */
            static bool readDerivedBodies( const vector<uint8>& bytes, vector<SpawnedChildState>& outListBody )
            {
                outListBody.clear();
                Archive arch( bytes.data(), bytes.size() );
                uint32  count = 0;
                arch >> count;
                if ( arch.isError() || count > arch.getRemainingBytes() / kMinDerivedBodyBytes )
                    return false;
                outListBody.resize( count );
                for ( uint32 index = 0; index < count; ++index )
                {
                    uint64 savedKey = 0;
                    arch >> savedKey >> outListBody[index]._bytes;
                    outListBody[index]._key = SpawnedChildKey::fromSavedValue( savedKey );
                    const bool bOutOfOrder  = index > 0 && ( outListBody[index]._key < outListBody[index - 1]._key || outListBody[index]._key == outListBody[index - 1]._key );
                    if ( arch.isError() || bOutOfOrder )
                        return false;
                }
                return arch.getRemainingBytes() == 0;
            }

            /** @brief `captureObject` 바이트의 기록 하나입니다(형식 이름 · 열쇠 · 상태 바이트). */
            struct CapturedEntry
            {
                string        _typeName;
                string        _stableKey;
                vector<uint8> _stateBytes;
            };

            /**
             * @brief @p entry 가 등록 없는 이름으로 같은 컴포넌트의 같은 바이트를 한 번 더 실은 기록이면 true 입니다.
             * @details 바탕 코덱과 파생 등록이 함께 있던 때의 세이브(`HousingPlotComponent`)가 이 꼴이다. 상태는 짝 기록이 돌려주므로 버려도 잃는 것이 없다.
             *          바이트가 다르거나 짝이 없으면 남아 `restoreObject` 가 경고한다.
             */
            static bool isRepeatedEntry( const vector<CapturedEntry>& listEntry, const CapturedEntry& entry )
            {
                if ( string_view( entry._typeName ) == kDerivedBodiesName || NamedEntryRegistry<ComponentStateCodec>::find( entry._typeName ) != nullptr )
                    return false;
                return ContainerUtil::containsIf( listEntry, [&entry]( const CapturedEntry& other )
                {
                    return other._stableKey == entry._stableKey && other._stateBytes == entry._stateBytes && NamedEntryRegistry<ComponentStateCodec>::find( other._typeName ) != nullptr;
                } );
            }

            /** @brief `captureObject` 바이트를 기록마다 @p outListEntry 에 읽습니다. 겹친 기록(`isRepeatedEntry`)은 뺍니다. 깨진 뒤는 읽지 않고(그때까지 읽은 것만 둔다) false 입니다. */
            [[nodiscard]] static bool readCapturedEntries( const vector<uint8>& bytes, vector<CapturedEntry>& outListEntry )
            {
                outListEntry.clear();
                Archive arch( bytes.data(), bytes.size() );
                while ( arch.getRemainingBytes() > 0 && arch.isError() == false )
                {
                    CapturedEntry entry;
                    arch >> entry._typeName >> entry._stableKey >> entry._stateBytes;
                    if ( arch.isError() == false )
                        outListEntry.push_back( std::move( entry ) );
                }
                for ( size_t index = 0; index < outListEntry.size(); )
                {
                    if ( isRepeatedEntry( outListEntry, outListEntry[index] ) )
                        outListEntry.erase( outListEntry.begin() + static_cast<ptrdiff_t>( index ) ); // 짝은 등록된 이름이라 지워지지 않는다
                    else
                        ++index;
                }
                return arch.isError() == false;
            }

            static void writeCapturedEntry( Archive& arch, const CapturedEntry& entry ) { arch << string_view( entry._typeName ) << string_view( entry._stableKey ) << entry._stateBytes; }

            /** @brief @p listEntry 에서 @p wanted 와 형식 이름 · 열쇠가 같은 기록입니다. 없으면 nullptr 입니다. */
            static const CapturedEntry* findSameEntry( const vector<CapturedEntry>& listEntry, const CapturedEntry& wanted )
            {
                for ( const CapturedEntry& entry : listEntry )
                {
                    if ( entry._typeName == wanted._typeName && entry._stableKey == wanted._stableKey )
                        return &entry;
                }
                return nullptr;
            }

            /** @brief 기록 하나(@p stableKey 의 주인, @p stateBytes)의 몸 상태를 매니저에 둡니다. 주인이 없거나 바이트가 깨졌으면 경고하고 버린다(몸은 새 판의 값으로 선다). */
            static void restoreDerivedBodies( GameObject& object, const string& stableKey, const vector<uint8>& stateBytes, const shared_ptr<const ObjectIDRemap>& pRemap )
            {
                Component* const          pKeyed   = ComponentStableKey::findComponent( &object, stableKey ); // 지울 예정인 컴포넌트는 찾지 않는다
                Component* const          pSpawner = pKeyed != nullptr && pKeyed->isTransient() == false ? pKeyed : nullptr;
                GameObjectManager* const  pManager = object.getMutableManager();
                vector<SpawnedChildState> listBody;
                const bool                bNoTarget = pSpawner == nullptr || pManager == nullptr;
                if ( bNoTarget || readDerivedBodies( stateBytes, listBody ) == false )
                {
                    SW_LOG_WARNING_ID( "ComponentStateCodec.DerivedBodiesUnreadable", "The saved state of the bodies spawned by component '%#' on '%#' has no spawner to go to or does not read - they start fresh",
                                       stableKey, object.getName().c_str() );
                    return;
                }
                for ( SpawnedChildState& body : listBody )
                {
                    body._pRemap = pRemap;
                }
                pManager->restoreDerivedStates( *pSpawner, std::move( listBody ) );
            }
        };
    } // namespace

    // 함수 정적이라 다른 .cpp 의 정적 초기화가 먼저 와도 비어 있는 채로 만들어진다.
    SW_DEFINE_REGISTRY( ComponentStateCodec::getEntries, RegistrationList<const ComponentStateCodec> )

    bool ComponentStateCodec::isEntryValid() const
    {
        return _pTypeName != nullptr && _pGetType != nullptr && _pWrite != nullptr && _pRestore != nullptr;
    }

    bool ComponentStateCodec::hasCodecFor( const TypeInfo& type )
    {
        return ContainerUtil::containsIf( getEntries().getItems(), [&type]( const ComponentStateCodec* pCodec )
        { return type.isDerivedFrom( pCodec->_pGetType() ); } );
    }

    bool ComponentStateCodec::captureObject( const GameObject& object, vector<uint8>& outBytes, vector<uint64>* pListObjectIDRecord )
    {
        outBytes.clear();
        Archive                        arch;
        uint32                         count = 0;
        vector<uint8>                  stateBytes;
        vector<SpawnedChildState>      listBody;
        string                         componentKey;
        const GameObjectManager* const pManager = object.getManager();
        for ( Component* pComponent : object.getComponents() )
        {
            if ( pComponent == nullptr || pComponent->isTransient() )
                continue;         // 파생 컴포넌트는 상태가 아니다
            componentKey.clear(); // 실을 기록이 처음 나올 때 한 번 만든다
            // 파생이 없는 주인(대부분)은 장부 잠금 하나로 거른다 — `SpawnedChildRegistry::hasStateOf` 가 거짓이면 두 모으기(읽은 상태 · 산 기록)가 모두 비어 있다.
            listBody.clear();
            bool bBodiesCaptured = true;
            if ( pManager != nullptr && pManager->getSpawnedChildren().hasStateOf( pComponent->getHandle() ) )
                bBodiesCaptured = ComponentStateCodecInternal::collectDerivedBodies( *pManager, *pComponent, listBody, pListObjectIDRecord );
            if ( bBodiesCaptured && listBody.empty() == false )
                bBodiesCaptured = ComponentStateCodecInternal::writeDerivedBodies( listBody, stateBytes );
            if ( bBodiesCaptured == false )
            {
                SW_LOG_ERROR_ID( "ComponentStateCodec.DerivedBodiesNotCaptured", "%# on '%#': the state of the bodies it spawned could not be captured - the object's state is not captured", pComponent->getTypeName().c_str(),
                                 pComponent->getOwnerName().c_str() );
                return false;
            }
            if ( listBody.empty() == false )
            {
                componentKey = ComponentStableKey::makeKey( pComponent );
                arch << ComponentStateCodecInternal::kDerivedBodiesName << string_view( componentKey ) << stateBytes;
                ++count;
            }
            for ( const ComponentStateCodec* pCodec : getEntries().getItems() )
            {
                if ( ComponentStateCodecInternal::matchesCodec( pComponent, *pCodec ) == false )
                    continue;
                stateBytes.clear();
                if ( pCodec->_pWrite( *pComponent, stateBytes, pListObjectIDRecord ) == false )
                {
                    SW_LOG_ERROR_ID( "ComponentStateCodec.WriteFailed", "%# on '%#': the state could not be written (over the length limit) - the object's state is not captured", pComponent->getTypeName().c_str(),
                                     pComponent->getOwnerName().c_str() );
                    return false; // 한 컴포넌트를 빼고 이어 가면 일부만 실린 상태가 저장 · 리플레이 키로 성공처럼 나간다
                }
                if ( stateBytes.empty() )
                    continue; // 지금 실을 상태가 없다고 답한 컴포넌트 — 되돌린 쪽은 데이터의 처음 상태로 시작한다
                if ( componentKey.empty() )
                    componentKey = ComponentStableKey::makeKey( pComponent );
                arch << string_view( pCodec->_pTypeName ) << string_view( componentKey ) << stateBytes;
                ++count;
            }
        }
        if ( arch.isError() )
        {
            SW_LOG_ERROR_ID( "ComponentStateCodec.ObjectStateOverLimit", "Object '%#': its component state is over the length limit - it is not captured", object.getName().c_str() );
            return false;
        }
        if ( count > 0 )
            arch.writeData( outBytes );
        return true;
    }

    string ComponentStateCodec::describeChangedEntries( const vector<uint8>& before, const vector<uint8>& after )
    {
        using CapturedEntry = ComponentStateCodecInternal::CapturedEntry;
        vector<CapturedEntry> listBefore;
        vector<CapturedEntry> listAfter;
        (void)ComponentStateCodecInternal::readCapturedEntries( before, listBefore ); // 진단 글이다 — 깨진 뒤는 읽은 데까지만 견준다
        (void)ComponentStateCodecInternal::readCapturedEntries( after, listAfter );   // 위와 같다
        string     text;
        const auto appendEntry = [&text]( const CapturedEntry& entry )
        {
            if ( text.empty() == false )
                text += ", ";
            text += entry._typeName;
            text += "(";
            text += entry._stableKey;
            text += ")";
        };
        for ( const CapturedEntry& entry : listBefore )
        {
            const CapturedEntry* const pAfter = ComponentStateCodecInternal::findSameEntry( listAfter, entry );
            if ( pAfter == nullptr || pAfter->_stateBytes != entry._stateBytes )
                appendEntry( entry );
        }
        for ( const CapturedEntry& entry : listAfter )
        {
            if ( ComponentStateCodecInternal::findSameEntry( listBefore, entry ) == nullptr )
                appendEntry( entry );
        }
        return text;
    }

    void ComponentStateCodec::restoreChangedEntries( GameObject& object, const vector<uint8>& bytes, const vector<uint8>& current, const shared_ptr<const ObjectIDRemap>& pRemap )
    {
        using Internal = ComponentStateCodecInternal;
        vector<Internal::CapturedEntry> listCurrent;
        vector<Internal::CapturedEntry> listSaved;
        (void)Internal::readCapturedEntries( current, listCurrent ); // 둘 다 방금 `captureObject` 가 쓰거나 `restoreObject` 가 읽은 바이트다
        (void)Internal::readCapturedEntries( bytes, listSaved );     // 위와 같다
        vector<const Internal::CapturedEntry*> listChanged;
        for ( const Internal::CapturedEntry& entry : listSaved )
        {
            if ( string_view( entry._typeName ) == Internal::kDerivedBodiesName )
                continue;
            const Internal::CapturedEntry* const pCurrent = Internal::findSameEntry( listCurrent, entry );
            if ( pCurrent == nullptr || pCurrent->_stateBytes != entry._stateBytes )
                listChanged.push_back( &entry );
        }
        if ( listChanged.empty() )
            return;
        // 몸 상태는 주인의 시작이 몸을 다시 세우며 이미 짝지었다. 주인을 다시 입히지 않으면 그 짝을 둔다.
        // 주인을 다시 입히면 주인은 상태를 받으며 몸을 다시 세운다(`GameModeComponent::onStateApplied`). 그 주인의 몸 상태도 함께 다시 두어야 새 몸이 그 상태를 받는다.
        Archive arch;
        for ( const Internal::CapturedEntry& entry : listSaved )
        {
            if ( string_view( entry._typeName ) != Internal::kDerivedBodiesName )
                continue;
            for ( const Internal::CapturedEntry* pChanged : listChanged )
            {
                if ( pChanged->_stableKey == entry._stableKey )
                {
                    Internal::writeCapturedEntry( arch, entry );
                    break;
                }
            }
        }
        for ( const Internal::CapturedEntry* pChanged : listChanged )
        {
            Internal::writeCapturedEntry( arch, *pChanged );
        }
        vector<uint8> changed;
        arch.writeData( changed );
        restoreObject( object, changed, pRemap );
    }

    void ComponentStateCodec::finishRestore( Component& component, bool bRestored )
    {
        if ( bRestored == false )
        {
            SW_LOG_WARNING_ID( "ComponentStateCodec.SavedStateUnreadable", "%# on '%#': the saved state did not read - it keeps its current state", component.getTypeName().c_str(),
                               component.getOwnerName().c_str() );
        }
        component.onStateApplied( bRestored );
    }

    void ComponentStateCodec::restoreObject( GameObject& object, const vector<uint8>& bytes, const shared_ptr<const ObjectIDRemap>& pRemap )
    {
        using CapturedEntry = ComponentStateCodecInternal::CapturedEntry;
        vector<CapturedEntry> listEntry;
        if ( ComponentStateCodecInternal::readCapturedEntries( bytes, listEntry ) == false )
            SW_LOG_ERROR_ID( "ComponentStateCodec.StateCorrupted", "The saved component state of '%#' is corrupted - the rest of it is not restored", object.getName().c_str() );
        // 몸 상태를 주인 상태보다 먼저 둔다 — 주인이 상태를 받으며 바로 다시 세워도 짝지어진다.
        for ( const CapturedEntry& entry : listEntry )
        {
            if ( string_view( entry._typeName ) == ComponentStateCodecInternal::kDerivedBodiesName )
                ComponentStateCodecInternal::restoreDerivedBodies( object, entry._stableKey, entry._stateBytes, pRemap );
        }
        for ( CapturedEntry& entry : listEntry )
        {
            const string& typeName  = entry._typeName;
            const string& stableKey = entry._stableKey;
            if ( string_view( typeName ) == ComponentStateCodecInternal::kDerivedBodiesName )
                continue;
            const ComponentStateCodec* const pFound  = NamedEntryRegistry<ComponentStateCodec>::find( typeName );
            Component* const                 pKeyed  = pFound != nullptr ? ComponentStableKey::findComponent( &object, stableKey ) : nullptr;
            Component* const                 pTarget = pKeyed != nullptr && ComponentStateCodecInternal::matchesCodec( pKeyed, *pFound ) ? pKeyed : nullptr;
            if ( pTarget == nullptr )
            {
                SW_LOG_WARNING_ID( "ComponentStateCodec.TargetMissing", "The saved state of component '%#' (%#) on '%#' has no component or registered type to go to - it starts fresh", typeName, stableKey,
                                   object.getName().c_str() );
                continue;
            }
            pFound->_pRestore( *pTarget, std::move( entry._stateBytes ), pRemap );
        }
    }
} // namespace sw
