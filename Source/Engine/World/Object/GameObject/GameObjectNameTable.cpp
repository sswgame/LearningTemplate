#include "pch.h"

#include "Engine/World/Object/GameObject/GameObjectNameTable.h"

#include "Core/Base/CharUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    namespace
    {
        struct GameObjectNameTableInternal
        {
            /** @brief 이름 @p name 의 밑 이름 색인 키입니다(`computeBaseName` 이 그대로면 이름 자신 — 해시를 다시 만들지 않는다). */
            static hashed_string makeBaseNameKey( const hashed_string& name )
            {
                const string_view text{ name.c_str() };
                const string_view base = GameObjectNameTable::computeBaseName( text );
                return base.size() == text.size() ? name : hashed_string( base.data(), static_cast<uint32>( base.size() ) );
            }
        };
    } // namespace

    string_view GameObjectNameTable::computeBaseName( string_view name )
    {
        const size_t underscore = name.rfind( '_' );
        const bool   bHasNumber = underscore != string_view::npos && underscore + 1 < name.size() && name[underscore + 1] != '0';
        if ( bHasNumber == false )
            return name;
        for ( size_t index = underscore + 1; index < name.size(); ++index )
        {
            if ( CharUtil::isDigit( name[index] ) == false )
                return name;
        }
        return name.substr( 0, underscore );
    }

    hashed_string GameObjectNameTable::add( const hashed_string& requested, GameObject* pObject )
    {
        NameEntry           nameEntry{};
        const hashed_string uniqueName = makeUniqueName( requested, nameEntry );
        nameEntry._pObject             = pObject;
        _mapNameToObject.insert_or_assign( uniqueName, nameEntry );
        _mapBaseNameToObject[GameObjectNameTableInternal::makeBaseNameKey( uniqueName )].insert_or_assign( pObject, uniqueName );
        return uniqueName;
    }

    hashed_string GameObjectNameTable::rename( const hashed_string& oldName, const hashed_string& newName, GameObject* pObject )
    {
        const auto oldIt         = _mapNameToObject.find( oldName );
        const bool bOwnsOldEntry = oldIt != _mapNameToObject.end() && oldIt->second._pObject == pObject;

        // 번호를 붙여 받은 이름(`Bullet_3`)을 그 밑 이름(`Bullet`)으로 되돌리는데 밑 이름을 다른 오브젝트가 쓰고 있으면, 다시 유일화해도
        // 번호만 바뀐다. 그대로 둔다. 프리팹 스폰이 그 경우다. 만들 때 `Bullet_3`, 상태를 읽으며 저장된 이름 `Bullet` 으로 한 번,
        // 인스턴스 이름을 다시 설정하며 또 한 번 바뀐다. 그때마다 유일화하면 스폰 하나가 번호 셋(intern 셋)을 쓴다.
        const bool bKeepRenumberedName = bOwnsOldEntry && oldIt->second._suffix != 0 && oldIt->second._baseName == newName && isNameTaken( newName );
        if ( bKeepRenumberedName )
            return oldName;
        if ( bOwnsOldEntry )
        {
            releaseNameSuffix( oldIt->second );
            _mapNameToObject.erase( oldIt );
        }
        removeBaseName( oldName, pObject );
        return add( newName, pObject );
    }

    void GameObjectNameTable::remove( GameObject* pObject )
    {
        const hashed_string name   = pObject->getName();
        const auto          nameIt = _mapNameToObject.find( name );
        if ( nameIt != _mapNameToObject.end() && nameIt->second._pObject == pObject )
        {
            releaseNameSuffix( nameIt->second );
            _mapNameToObject.erase( nameIt );
        }
        removeBaseName( name, pObject );
    }

    GameObject* GameObjectNameTable::find( const hashed_string& name ) const
    {
        const auto it = _mapNameToObject.find( name );
        if ( it == _mapNameToObject.end() )
            return nullptr;
        GameObject* const pObject = it->second._pObject;
        return ( pObject != nullptr && pObject->isPendingDestroy() == false ) ? pObject : nullptr;
    }

    template <typename TObject>
    void GameObjectNameTable::collectByBaseName( const hashed_string& baseName, vector<TObject*>& outListGameObject ) const
    {
        outListGameObject.clear();
        const auto it = _mapBaseNameToObject.find( baseName );
        if ( it == _mapBaseNameToObject.end() )
            return;
        for ( const auto& entry : it->second )
        {
            if ( entry.first->isPendingDestroy() == false )
                outListGameObject.push_back( entry.first );
        }
    }
    template void GameObjectNameTable::collectByBaseName<GameObject>( const hashed_string&, vector<GameObject*>& ) const;
    template void GameObjectNameTable::collectByBaseName<const GameObject>( const hashed_string&, vector<const GameObject*>& ) const;

    void GameObjectNameTable::clear()
    {
        _mapNameToObject.clear();
        _mapNameSuffix.clear();
        _mapBaseNameToObject.clear();
    }

    hashed_string GameObjectNameTable::makeUniqueName( const hashed_string& requested, NameEntry& outEntry )
    {
        if ( isNameTaken( requested ) == false )
            return requested;

        // 번호를 붙여도 버퍼(128)에 들게 밑 이름을 자른다. 글자 한가운데서 자르면 깨진 UTF-8 이름이 intern 된다.
        string_view baseView = requested.view();
        if ( baseView.empty() )
            baseView = GameObject::kDefaultName;
        baseView = baseView.substr( 0, StringUtil::floorToUTF8Boundary( baseView, kMaxBaseNameBytes ) );

        // 이름마다 번호 상태를 기억한다(언리얼의 MakeUniqueObjectName 에 해당). 매번 _2 부터 다시 물으면 같은
        // 이름 N 개일 때 생성 하나가 N 번 조회다(8000 개에 2.6 초). 지운 오브젝트의 번호부터 재사용한다(`NameSuffixState`).
        // 번호의 상한을 두지 않는다. 남이 직접 받아 쓴 번호 이름은 살아 있는 오브젝트 수만큼이라 반복은 그 안에서 끝난다.
        StringBuilder<constant::buffer::kMax128> sb;
        const hashed_string                      baseKey( baseView.data(), static_cast<uint32>( baseView.size() ) );
        NameSuffixState&                         suffixState = _mapNameSuffix[baseKey];
        for ( ;; )
        {
            uint32 nameSuffix = 0;
            if ( suffixState._freeSuffix.tryPop( nameSuffix ) == false )
                nameSuffix = suffixState._nextSuffix++;
            sb.clear();
            sb.append( baseView ).append( '_' ).append( nameSuffix );
            // 풀이 차면 엔진의 모든 새 이름(에셋 경로 · 태그 · 프로퍼티)이 조용히 None 이 된다. 그 전에 오브젝트 이름 몫에서 멈춘다(언리얼 FNamePool 도 차면 멈춘다).
            // 풀 전체가 아니라 번호 이름이 새로 넣은 수만 본다. 다른 쪽이 채운 풀 때문에 스폰이 멈추지 않는다. 몫은 풀(프로세스)이 세어 엔진 · 매니저가 여럿이어도 하나다.
            const bool bNewName = hashed_string::findInterned( sb.view() ).empty();
            if ( bNewName && HashedStringPool::tryClaimNumberedName() == false )
                SW_LOW_LEVEL_FATAL( "GameObjectNameTable: numbered object names used up their share of the global name pool - give spawned objects reused names" ); // 매니저 잠금 안이라 로거를 거치지 않는다(잠금은 잎이다)
            const hashed_string candidate( sb.c_str(), sb.size() );
            if ( isNameTaken( candidate ) == false )
            {
                // 같은 이름으로 여럿 만드는 것은 정상 사용(총알, 스폰)이라 조용히 번호를 붙인다(언리얼 MakeUniqueObjectName 도 조용하다).
                outEntry._baseName = baseKey;
                outEntry._suffix   = nameSuffix;
                return candidate;
            }
            // 그 번호의 이름을 다른 오브젝트가 직접 받아 쓰고 있다(누가 `Bullet_7` 로 만들었다). 번호를 버린다. 그 오브젝트는
            // 번호를 붙여 만든 이름이 아니라 사라져도 번호로 돌아오지 않는다.
        }
    }

    void GameObjectNameTable::releaseNameSuffix( const NameEntry& nameEntry )
    {
        if ( nameEntry._suffix == 0 )
            return;
        const auto stateIt = _mapNameSuffix.find( nameEntry._baseName );
        if ( stateIt != _mapNameSuffix.end() )
            stateIt->second._freeSuffix.push( nameEntry._suffix );
    }

    void GameObjectNameTable::removeBaseName( const hashed_string& name, GameObject* pObject )
    {
        const auto it = _mapBaseNameToObject.find( GameObjectNameTableInternal::makeBaseNameKey( name ) );
        if ( it == _mapBaseNameToObject.end() )
            return;
        (void)it->second.erase( pObject ); // 없으면 이미 빠진 것이다
        if ( it->second.empty() )
            _mapBaseNameToObject.erase( it );
    }
} // namespace sw
