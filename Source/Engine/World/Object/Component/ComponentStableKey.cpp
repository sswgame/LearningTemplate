#include "pch.h"

#include "Engine/World/Object/Component/ComponentStableKey.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/SecureRandom.h"
#include "Core/String/StringBuilder.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct ComponentStableKeyInternal
        {
            /** @brief id 를 적지 않은 컴포넌트의 id 를 섞을 글(`이름#순번`)입니다. */
            static string makeOccurrenceText( string_view baseName, int32 occurrence )
            {
                StringBuilder<constant::buffer::kMax128> key;
                key.appendFormat( "%##%#", baseName, occurrence );
                return key.toString();
            }

            /** @brief 오브젝트의 컴포넌트를 목록 칸으로 옮깁니다(오브젝트 순서). @p outIndex 는 @p pTarget 의 자리입니다(없으면 그대로). */
            static vector<ComponentLocalIDSlot> collectSlots( const GameObject& owner, const Component* pTarget, size_t& outIndex )
            {
                // 삭제 예정 컴포넌트도 센다 — 표시만 하고 목록에서 빼기 전(틱 뒤 `removeComponent` 가 굳힌다)에 형제의 id 가 흔들리지 않게.
                vector<ComponentLocalIDSlot> listSlot;
                for ( const Component* pComp : owner.getComponents() )
                {
                    if ( pComp == nullptr )
                        continue;
                    if ( pComp == pTarget )
                        outIndex = listSlot.size();
                    listSlot.push_back( ComponentLocalIDSlot{ string( ComponentStableKey::getBaseName( pComp ) ), pComp->getStoredLocalID(), 0 } );
                }
                ComponentStableKey::resolveLocalIDs( listSlot );
                return listSlot;
            }

            /** @brief 운영체제 난수 64 비트(0 이 아닌 값)입니다. */
            static uint64 makeRandomID()
            {
                const uint64 id = SecureRandom::nextUint64();
                return id != 0 ? id : 1;
            }
        };
    } // namespace

    string_view ComponentStableKey::getBaseName( const Component* pComp )
    {
        if ( pComp == nullptr )
            return "Component";

        // 이름이 먼저다 — 상태와 함께 저장된다(언리얼의 컴포넌트 이름 자리). 이름이 없는 상태는 타입 이름으로 읽혀 키가 그대로다.
        // 이름의 글은 intern 된 저장소에 살아 뷰를 돌려줘도 된다.
        const hashed_string componentName = pComp->getComponentName();
        if ( componentName.empty() == false )
            return componentName.view();
        const TypeInfo* pTypeInfo = pComp->getTypeInfo();
        if ( pTypeInfo != nullptr )
        {
            if ( pTypeInfo->_name.empty() == false )
                return pTypeInfo->_name.c_str();
            if ( pTypeInfo->_fullyQualifiedName.empty() == false )
                return pTypeInfo->_fullyQualifiedName.c_str();
        }
        return "Component";
    }

    void ComponentStableKey::resolveLocalIDs( vector<ComponentLocalIDSlot>& inoutListSlot )
    {
        unordered_set<uint64> uniqueTaken;
        for ( const ComponentLocalIDSlot& slot : inoutListSlot )
        {
            if ( slot._storedID != 0 )
                uniqueTaken.insert( slot._storedID );
        }
        unordered_map<string, int32> mapOccurrence;
        for ( ComponentLocalIDSlot& slot : inoutListSlot )
        {
            int32& occurrence = mapOccurrence[slot._baseName]; // 같은 이름을 모두 센다(적힌 id 가 있어도) — 적힌 형제가 있어도 순번이 그대로다
            if ( slot._storedID != 0 )
            {
                slot._resolved = slot._storedID;
                ++occurrence;
                continue;
            }
            const string occurrenceText = ComponentStableKeyInternal::makeOccurrenceText( slot._baseName, occurrence );
            ++occurrence;
            uint64 id = Hash::compute( occurrenceText.data(), occurrenceText.size(), TextCase::Exact );
            while ( id == 0 || ContainerUtil::contains( uniqueTaken, id ) )
            {
                id = Hasher{}.add( id ).add( occurrenceText, TextCase::Exact ).finish(); // 결정적으로 다시 섞는다 — 같은 목록은 같은 답
            }
            uniqueTaken.insert( id );
            slot._resolved = id;
        }
    }

    const Component* ComponentStableKey::findDuplicateLocalID( const GameObject& owner )
    {
        // 오브젝트의 컴포넌트는 몇 개라 집합을 만들지 않고 앞 형제와 견준다 — 상태 로드마다 도는 길이라 할당이 없어야 한다.
        for ( const Component* pComp : owner.getComponents() )
        {
            if ( pComp == nullptr || pComp->getStoredLocalID() == 0 )
                continue;
            for ( const Component* pEarlier : owner.getComponents() )
            {
                if ( pEarlier == pComp )
                    break;
                if ( pEarlier != nullptr && pEarlier->getStoredLocalID() == pComp->getStoredLocalID() )
                    return pComp;
            }
        }
        return nullptr;
    }

    uint64 ComponentStableKey::getLocalID( const Component* pComp )
    {
        if ( pComp == nullptr )
            return 0;
        if ( pComp->getStoredLocalID() != 0 )
            return pComp->getStoredLocalID();
        size_t                             index    = 0;
        const vector<ComponentLocalIDSlot> listSlot = ComponentStableKeyInternal::collectSlots( pComp->getOwner(), pComp, index );
        return index < listSlot.size() ? listSlot[index]._resolved : 0;
    }

    void ComponentStableKey::freezeLocalIDs( GameObject& owner )
    {
        size_t                             unused   = 0;
        const vector<ComponentLocalIDSlot> listSlot = ComponentStableKeyInternal::collectSlots( owner, nullptr, unused );
        size_t                             index    = 0;
        for ( Component* pComp : owner.getComponents() )
        {
            if ( pComp == nullptr )
                continue;
            if ( pComp->_localID == 0 )
                pComp->_localID = listSlot[index]._resolved;
            ++index;
        }
    }

    void ComponentStableKey::freezeLocalID( Component* pComp )
    {
        if ( pComp != nullptr && pComp->_localID == 0 )
            pComp->_localID = getLocalID( pComp );
    }

    void ComponentStableKey::assignFreshLocalID( Component* pComp )
    {
        if ( pComp == nullptr )
            return;
        // 형제를 굳히지 않는다 — 로드 중(모르는 타입 보관 `MissingComponent`)에도 불리고, 끝에 붙은 컴포넌트는 앞 형제의 순번을 바꾸지 않는다.
        const GameObject&     owner = pComp->getOwner();
        unordered_set<uint64> uniqueTaken;
        for ( const Component* pOther : owner.getComponents() )
        {
            if ( pOther != nullptr && pOther != pComp )
                uniqueTaken.insert( pOther->getStoredLocalID() );
        }
        uint64 id = ComponentStableKeyInternal::makeRandomID();
        while ( ContainerUtil::contains( uniqueTaken, id ) )
        {
            id = ComponentStableKeyInternal::makeRandomID();
        }
        pComp->_localID = id;
    }

    uint64 ComponentStableKey::makeRandomLocalID()
    {
        return ComponentStableKeyInternal::makeRandomID();
    }

    void ComponentStableKey::restoreLocalID( Component* pComp, uint64 localID )
    {
        if ( pComp != nullptr )
            pComp->_localID = localID;
    }

    string ComponentStableKey::formatKey( uint64 localID )
    {
        string key( 1, kLocalIDPrefix );
        HexUtil::appendUint64( key, localID, CharUtil::kMaxHexDigitCount );
        return key;
    }

    optional<uint64> ComponentStableKey::parseKey( string_view key )
    {
        if ( key.size() != CharUtil::kMaxHexDigitCount + 1 || key[0] != kLocalIDPrefix )
            return nullopt;
        uint64 localID = 0;
        if ( CharUtil::tryParseHexFixed( key.substr( 1 ), localID ) == false || localID == 0 )
            return nullopt;
        return localID;
    }

    string ComponentStableKey::makeKey( const Component* pComp )
    {
        const uint64 localID = getLocalID( pComp );
        return localID != 0 ? formatKey( localID ) : string{};
    }

    Component* ComponentStableKey::findComponent( GameObject* pOwner, string_view key )
    {
        if ( pOwner == nullptr || key.empty() )
            return nullptr;
        const optional<uint64> localID = parseKey( key );
        if ( localID.has_value() == false )
            return nullptr;
        // 적힌 id 는 `resolveLocalIDs` 가 그대로 두고 정해 주는 id 는 적힌 것을 피한다. 적힌 것에서 찾으면 목록(이름 복사)을 만들지 않는다.
        for ( Component* pComp : pOwner->getComponents() )
        {
            const bool bStoredMatch = pComp != nullptr && pComp->getStoredLocalID() == *localID;
            if ( bStoredMatch && pComp->isPendingDestroy() == false )
                return pComp;
        }
        size_t                             unused   = 0;
        const vector<ComponentLocalIDSlot> listSlot = ComponentStableKeyInternal::collectSlots( *pOwner, nullptr, unused );
        size_t                             index    = 0;
        for ( Component* pComp : pOwner->getComponents() )
        {
            if ( pComp == nullptr )
                continue;
            if ( listSlot[index]._resolved == *localID && pComp->isPendingDestroy() == false )
                return pComp;
            ++index;
        }
        return nullptr;
    }
} // namespace sw
