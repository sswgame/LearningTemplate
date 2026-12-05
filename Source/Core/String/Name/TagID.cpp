#include "pch.h"

#include "Core/String/Name/TagID.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/LifetimeScope.h"
#include "Core/String/Name/NameHashIndex.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct TagRegistryInternal
        {
            /** @brief 선언된 태그 하나입니다. */
            struct Node
            {
                const utf8* _pName{ nullptr }; ///< 이름 풀의 글자(프로세스가 끝날 때까지 산다)
                uint64      _parentID{ 0 };    ///< 0 이면 뿌리 태그
            };
            using Index = NameHashIndex<uint64, Node>;

            static inline shared_mutex s_mutex;
            /**
             * @brief 태그 id → 선언입니다. 엔진 수명 범위가 소유합니다 — 글자를 든 이름 풀(`HashedStringPool::shutdown`)보다 먼저 닫히고,
             *        종료 누수 보고 전에 돌아갑니다.
             */
            static inline ScopeOwned<Index> s_index;

            /** @brief 이름의 id 입니다. 대소문자를 무시한다 — 이름 풀의 같음(`hashed_string`)과 같은 규칙이라 `Player` · `player` 는 한 태그다. */
            static uint64 hashName( string_view name ) { return Hash::compute( name.data(), name.size(), TextCase::IgnoreCase ); }

            /** @brief 잠금을 든 채로 @p name 의 선언을 찾습니다. 해시가 같아도 이름이 다르면 없음이다. */
            static const Node* findLocked( const Index& index, string_view name, uint64 id )
            {
                const Node* pNode = index.find( id );
                if ( pNode == nullptr || StringUtil::equals( string_view( pNode->_pName ), name, TextCase::IgnoreCase ) == false )
                    return nullptr;
                return pNode;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool TagID::isSubtagOf( const TagID& parentTag ) const
    {
        if ( getID() == parentTag.getID() )
            return true;
        const TagRegistryInternal::Index* pIndex = TagRegistryInternal::s_index.find();
        if ( parentTag.isValid() == false || pIndex == nullptr )
            return false;
        ScopedSharedLock<shared_mutex> lock{ TagRegistryInternal::s_mutex };
        uint64                         id = getID();
        while ( id != 0 )
        {
            const TagRegistryInternal::Node* pNode = pIndex->find( id );
            if ( pNode == nullptr )
                return false;
            id = pNode->_parentID;
            if ( id == parentTag.getID() )
                return true;
        }
        return false;
    }

    expected<TagID> TagRegistry::declare( TagID parent, string_view leafName )
    {
        if ( leafName.empty() || leafName.find( '.' ) != string_view::npos )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a tag name part is empty or holds '.' (nest <Tag> elements for the hierarchy)", leafName } );
        string fullName;
        if ( parent.isValid() )
        {
            if ( find( parent.getString() ).has_value() == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "the parent tag is not declared", leafName } );
            fullName.append( parent.getString() );
            fullName.push_back( '.' );
        }
        fullName.append( leafName );

        TagRegistryInternal::Index* pIndex = TagRegistryInternal::s_index.getOrCreate();
        if ( pIndex == nullptr )
            return unexpected( Error{ ErrorKind::Unsupported, "the tag table is closed (engine shutdown)", fullName } );
        const hashed_string      internedName{ string_view( fullName ) };
        const uint64             id = TagRegistryInternal::hashName( fullName );
        UniqueLock<shared_mutex> lock{ TagRegistryInternal::s_mutex };
        // 같은 태그를 두 표(팩)가 선언해도 된다(공용 뿌리 `State` 따위). 철자가 다르면 어느 쪽이 맞는지 모르므로 오류다.
        const TagRegistryInternal::Node* pExisting = pIndex->find( id );
        if ( pExisting != nullptr && string_view( pExisting->_pName ) != string_view( fullName ) )
            return unexpected( Error{ ErrorKind::AlreadyExists, "the tag is already declared with another spelling", fullName } );
        const expected<void> assigned = pIndex->assign( fullName, id, TagRegistryInternal::Node{ internedName.c_str(), parent.getID() } );
        if ( assigned.has_value() == false )
            return unexpected( assigned.error() );
        return TagID{ id, internedName.c_str() };
    }

    optional<TagID> TagRegistry::find( string_view name )
    {
        const TagRegistryInternal::Index* pIndex = TagRegistryInternal::s_index.find();
        if ( name.empty() || pIndex == nullptr )
            return nullopt;
        const uint64                     id = TagRegistryInternal::hashName( name );
        ScopedSharedLock<shared_mutex>   lock{ TagRegistryInternal::s_mutex };
        const TagRegistryInternal::Node* pNode = TagRegistryInternal::findLocked( *pIndex, name, id );
        if ( pNode == nullptr )
            return nullopt;
        return TagID{ id, pNode->_pName };
    }

    expected<TagID> TagRegistry::resolve( string_view name, string_view sourceName )
    {
        const optional<TagID> tag = find( name );
        if ( tag.has_value() )
            return *tag;
        SW_LOG_ERROR_ID( "TagRegistry.Undeclared", "%#: tag '%#' is not declared in the tag tables (<pack>/data/tags.xml) - declare it there or fix the spelling", sourceName, name );
        return unexpected( Error{ ErrorKind::NotFound, "the tag is not declared", name } );
    }

    TagID TagRegistry::requireNative( string_view name )
    {
        const optional<TagID> tag = find( name );
        if ( tag.has_value() == false )
            reportFatalError( "TagRegistry: the code names tag '%#' but the tag tables (<pack>/data/tags.xml) do not declare it", name );
        return *tag;
    }

    TagID TagRegistry::getParent( TagID tag )
    {
        const TagRegistryInternal::Index* pIndex = TagRegistryInternal::s_index.find();
        if ( tag.isValid() == false || pIndex == nullptr )
            return TagID{};
        ScopedSharedLock<shared_mutex>   lock{ TagRegistryInternal::s_mutex };
        const TagRegistryInternal::Node* pNode = pIndex->find( tag.getID() );
        if ( pNode == nullptr || pNode->_parentID == 0 )
            return TagID{};
        const TagRegistryInternal::Node* pParent = pIndex->find( pNode->_parentID );
        return pParent != nullptr ? TagID{ pNode->_parentID, pParent->_pName } : TagID{};
    }

    size_t TagRegistry::getCount()
    {
        const TagRegistryInternal::Index* pIndex = TagRegistryInternal::s_index.find();
        if ( pIndex == nullptr )
            return 0;
        ScopedSharedLock<shared_mutex> lock{ TagRegistryInternal::s_mutex };
        return pIndex->size();
    }

    void TagRegistry::collectAll( vector<TagID>& outListTag )
    {
        outListTag.clear();
        const TagRegistryInternal::Index* pIndex = TagRegistryInternal::s_index.find();
        if ( pIndex == nullptr )
            return;
        {
            ScopedSharedLock<shared_mutex> lock{ TagRegistryInternal::s_mutex };
            outListTag.reserve( pIndex->size() );
            pIndex->forEach( [&outListTag]( string_view name, const TagRegistryInternal::Node& node )
            { outListTag.push_back( TagID{ TagRegistryInternal::hashName( name ), node._pName } ); } );
        }
        VectorUtil::sort( outListTag, []( const TagID& lhs, const TagID& rhs )
        { return StringUtil::compare( lhs.getString(), rhs.getString(), TextCase::IgnoreCase ) < 0; } );
    }

    expected<void> TagRegistry::remove( TagID tag )
    {
        TagRegistryInternal::Index* pIndex = TagRegistryInternal::s_index.find();
        if ( tag.isValid() == false || pIndex == nullptr || pIndex->find( tag.getID() ) == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "the tag is not declared", tag.isValid() ? tag.getString() : "" } );
        UniqueLock<shared_mutex> lock{ TagRegistryInternal::s_mutex };
        bool                     bHasChild = false;
        pIndex->forEach( [&bHasChild, &tag]( string_view, const TagRegistryInternal::Node& node )
        { bHasChild = bHasChild || node._parentID == tag.getID(); } );
        if ( bHasChild )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the tag still has declared children (remove them first)", tag.getString() } );
        (void)pIndex->erase( tag.getID() );
        return {};
    }
} // namespace sw
