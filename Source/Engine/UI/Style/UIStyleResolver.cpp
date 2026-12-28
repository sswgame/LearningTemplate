#include "pch.h"

#include "Engine/UI/Style/UIStyleResolver.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"

#include "Engine/UI/Style/UIStyleSheetAsset.h"
#include "Engine/UI/WidgetTree/Widget.h"

namespace sw
{
    namespace
    {
        struct UIStyleResolverInternal
        {
            /** @brief 적용 순서입니다. 특정도가 낮은 것이 먼저이고(뒤가 이깁니다), 같으면 앞 시트와 앞 규칙이 먼저입니다. */
            static bool isAppliedBefore( const UIStyleRule* pLhs, uint32 lhsOrder, const UIStyleRule* pRhs, uint32 rhsOrder )
            {
                if ( pLhs->_selector._specificity != pRhs->_selector._specificity )
                    return pLhs->_selector._specificity < pRhs->_selector._specificity;
                return lhsOrder < rhsOrder;
            }

            static uint64 hashEntry( const vector<uint32>& ruleIndices, const UIComputedStyle* pParent )
            {
                uint64 hash = RandomMix::mix64( reinterpret_cast<uintptr_t>( pParent ) );
                for ( const uint32 ruleIndex : ruleIndices )
                {
                    hash = Hash::compute<HashAlgorithm::Local>( hash, ruleIndex );
                }
                return hash;
            }
        };
    } // namespace

    UIStyleResolver::UIStyleResolver()
        : _sheets{}
        , _rules{}
        , _entries{}
        , _hashToEntry{}
        , _matchScratchList{}
    {
    }

    UIStyleResolver::~UIStyleResolver() = default;

    void UIStyleResolver::setSheets( vector<shared_ptr<const UIStyleSheetAsset>> sheets )
    {
        _sheets = std::move( sheets );
        _rules.clear();
        _entries.clear();
        _hashToEntry.clear();
        uint32 order = 0;
        for ( const shared_ptr<const UIStyleSheetAsset>& sheet : _sheets )
        {
            if ( sheet == nullptr )
                continue;
            for ( const UIStyleRule& rule : sheet->_rules )
            {
                _rules.push_back( RuleRef{ &rule, order++ } );
            }
        }
        // 순서 번호가 모두 달라 비교가 전순서이므로 안정 정렬이 필요 없다.
        VectorUtil::sort( _rules, []( const RuleRef& lhs, const RuleRef& rhs )
        { return UIStyleResolverInternal::isAppliedBefore( lhs._pRule, lhs._order, rhs._pRule, rhs._order ); } );
    }

    shared_ptr<const UIComputedStyle> UIStyleResolver::getOrCreateStyle( const Widget& widget, const UIComputedStyle* pParentStyle, bool bNavigationMode, uint64& outAncestorKey )
    {
        // 맞는 규칙(적용 순서)과 조상 쪽 조각 열쇠.
        _matchScratchList.clear();
        uint64 ancestorKey{ 0 };
        for ( uint32 ruleIndex = 0; ruleIndex < static_cast<uint32>( _rules.size() ); ++ruleIndex )
        {
            const UIStyleSelector& selector = _rules[ruleIndex]._pRule->_selector;
            if ( selector.matches( widget, bNavigationMode ) )
                _matchScratchList.push_back( ruleIndex );
            for ( uint32 partIndex = 0; partIndex + 1 < static_cast<uint32>( selector._parts.size() ); ++partIndex )
            {
                if ( UIStyleSelector::matchesPart( selector._parts[partIndex], widget, bNavigationMode ) )
                    ancestorKey = Hash::compute<HashAlgorithm::Local>( ancestorKey, ( static_cast<uint64>( ruleIndex ) << 32 ) | partIndex );
            }
        }
        outAncestorKey = ancestorKey;

        const uint64 hash = UIStyleResolverInternal::hashEntry( _matchScratchList, pParentStyle );
        auto         iter = _hashToEntry.find( hash );
        if ( iter != _hashToEntry.end() )
        {
            for ( const uint32 entryIndex : iter->second )
            {
                const Entry& entry = _entries[entryIndex];
                if ( entry._pParent == pParentStyle && entry._ruleIndices == _matchScratchList )
                    return entry._style;
            }
        }

        shared_ptr<UIComputedStyle> style = make_shared<UIComputedStyle>();
        if ( pParentStyle != nullptr )
        {
            // 텍스트 필드는 부모가 정한 값을 먼저 물려받는다(CSS 상속 속성).
            for ( const UIStyleField field : EnumRange<UIStyleField>{} )
            {
                if ( EnumUtil::hasAnyFlag( UIStyleFieldTable::getFlags( field ), UIStyleFieldFlag::Inherited ) == false || pParentStyle->has( field ) == false )
                    continue;
                style->_setMask |= UIStyleFieldTable::makeBit( field );
                style->_value.copyFieldFrom( pParentStyle->_value, field ); // 어느 필드를 물려받는지는 표의 `UIStyleFieldFlag::Inherited` 하나가 정한다
            }
        }
        for ( const uint32 ruleIndex : _matchScratchList )
        {
            for ( const UIStyleAssignment& assignment : _rules[ruleIndex]._pRule->_assignments )
            {
                UIStyleSheetAsset::applyAssignment( assignment, style->_value );
                style->_setMask |= UIStyleFieldTable::makeBit( assignment._field );
            }
        }

        const uint32 entryIndex = static_cast<uint32>( _entries.size() );
        _entries.push_back( Entry{ _matchScratchList, pParentStyle, style } );
        _hashToEntry[hash].push_back( entryIndex );
        return style;
    }
} // namespace sw
