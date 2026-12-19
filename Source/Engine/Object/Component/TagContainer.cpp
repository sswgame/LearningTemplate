#include "pch.h"

#include "Engine/Object/Component/TagContainer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"

namespace sw
{
    namespace
    {
        struct TagContainerInternal
        {
            /** @brief 읽은 뒤 처리기입니다. 빈 글(`<item/>`)은 빈 태그로 읽힌다 — 선언되지 않은 이름은 TagID 처리기가 이미 로드 오류로 막았다. */
            static void normalizeRead( void* pValuePointer ) { static_cast<TagContainer*>( pValuePointer )->normalizeAndReport( "(read data)" ); }
        };
    } // namespace

    SW_SERIALIZE_POST_READ( sw::TagContainer, TagContainer, &TagContainerInternal::normalizeRead );

    TagContainer::TagContainer( std::initializer_list<TagID> tags )
    {
        _listTag.reserve( tags.size() );
        _listTag.assign( tags.begin(), tags.end() );
        (void)normalize();
    }

    uint32 TagContainer::normalize()
    {
        const size_t invalidCount = VectorUtil::removeIf( _listTag, []( const TagID& tag )
        { return tag.isValid() == false; } );
        VectorUtil::sortUnique( _listTag );
        return static_cast<uint32>( invalidCount );
    }

    void TagContainer::normalizeAndReport( const utf8* pOwnerName )
    {
        const uint32 invalidCount = normalize();
        if ( invalidCount > 0 )
            SW_LOG_ERROR_ID( "TagContainer.InvalidTagDropped", "the tag list of '%#' held %# invalid tag(s) - they are dropped; fix the tag list in the data", pOwnerName, invalidCount );
    }

    void TagContainer::addTag( TagID tag )
    {
        if ( tag.isValid() == false )
            return;

        auto it = std::lower_bound( _listTag.begin(), _listTag.end(), tag );
        if ( it == _listTag.end() || *it != tag )
        {
            const std::ptrdiff_t insertIndex = std::distance( _listTag.begin(), it );
            _listTag.insert( _listTag.begin() + insertIndex, tag );
        }
    }

    void TagContainer::removeTag( TagID tag )
    {
        auto it = std::lower_bound( _listTag.begin(), _listTag.end(), tag );
        if ( it != _listTag.end() && *it == tag )
            _listTag.erase( it );
    }

    bool TagContainer::hasTag( TagID tag, TagMatch match ) const
    {
        if ( match == TagMatch::Exact )
            return std::binary_search( _listTag.begin(), _listTag.end(), tag );
        return TagRegistry::containsSelfOrDescendant( _listTag, tag ); // 표 잠금 한 번으로 모든 태그를 본다
    }

    bool TagContainer::hasAllTags( const TagContainer& required ) const
    {
        for ( const TagID& requiredTag : required._listTag )
        {
            if ( hasTag( requiredTag, TagMatch::Hierarchy ) == false )
                return false;
        }
        return true;
    }

    bool TagContainer::hasAnyTag( const TagContainer& other ) const
    {
        for ( const TagID& otherTag : other._listTag )
        {
            if ( hasTag( otherTag, TagMatch::Hierarchy ) )
                return true;
        }
        return false;
    }

    bool TagContainer::hasTagOrAncestor( TagID tag ) const
    {
        return VectorUtil::containsIf( _listTag, [tag]( const TagID& parent )
        { return tag.isSubtagOf( parent ); } );
    }

    bool TagContainer::matchesTags( const TagContainer& required, const TagContainer& forbidden ) const
    {
        if ( hasAllTags( required ) == false )
            return false;

        if ( hasAnyTag( forbidden ) )
            return false;

        return true;
    }

    TagQuery TagQuery::createAnyMatch( const TagContainer& tags )
    {
        TagQuery query;
        query._rootExpr = TagQueryExpr::createAnyTagsMatch( tags );
        return query;
    }

    TagQuery TagQuery::createAllMatch( const TagContainer& tags )
    {
        TagQuery query;
        query._rootExpr = TagQueryExpr::createAllTagsMatch( tags );
        return query;
    }

    TagQuery TagQuery::createNoMatch( const TagContainer& tags )
    {
        TagQuery query;
        query._rootExpr = TagQueryExpr::createNoTagsMatch( tags );
        return query;
    }

    TagQuery TagQuery::createExpression( const TagQueryExpr& expr )
    {
        TagQuery query;
        query._rootExpr = expr;
        return query;
    }

    bool TagQuery::matches( const TagContainer& container ) const
    {
        if ( _rootExpr._type == TagQueryExprType::Undefined )
            return true;
        return evaluateExpr( _rootExpr, container );
    }

    bool TagQuery::evaluateExpr( const TagQueryExpr& expr, const TagContainer& container )
    {
        switch ( expr._type )
        {
            case TagQueryExprType::Undefined:
            {
                return true;
            }
            case TagQueryExprType::AnyTagsMatch:
            {
                return container.hasAnyTag( expr._tags );
            }
            case TagQueryExprType::AllTagsMatch:
            {
                return container.hasAllTags( expr._tags );
            }
            case TagQueryExprType::NoTagsMatch:
            {
                return container.hasAnyTag( expr._tags ) == false;
            }
            case TagQueryExprType::AnyExprMatch:
            {
                if ( expr._listSubExpr.empty() )
                    return true;
                for ( const TagQueryExpr& subExpr : expr._listSubExpr )
                {
                    if ( evaluateExpr( subExpr, container ) )
                        return true;
                }
                return false;
            }
            case TagQueryExprType::AllExprMatch:
            {
                if ( expr._listSubExpr.empty() )
                    return true;
                for ( const TagQueryExpr& subExpr : expr._listSubExpr )
                {
                    if ( evaluateExpr( subExpr, container ) == false )
                        return false;
                }
                return true;
            }
            case TagQueryExprType::NotExprMatch:
            {
                if ( expr._listSubExpr.empty() )
                    return true;
                return evaluateExpr( expr._listSubExpr[0], container ) == false;
            }
        }
        return false;
    }
} // namespace sw
