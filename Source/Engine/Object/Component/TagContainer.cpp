#include "pch.h"

#include "Engine/Object/Component/TagContainer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"

namespace sw
{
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
        return VectorUtil::containsIf( _listTag, [&]( const TagID& existingTag )
        { return existingTag.isSubtagOf( tag ) || existingTag == tag; } );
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
