#include "pch.h"

#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridViewState.h"

#include "Core/Base/Constants.h"

namespace sw::editor
{
    // 깃발 비트는 `clear` 가 모두 쓴다. 검사기는 몸통이 부른 함수의 대입을 초기화로 보지 않는다 — 초기화 목록에 다시 적으면 처음 값이 두 곳에 생긴다.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
    PropertyValueRow::PropertyValueRow()
    {
        clear(); // 깃발 · 값 칸의 처음 값은 `clear` 한 곳에 둔다(행을 다시 쓸 때도 같은 값이다)
    }

    void PropertyValueRow::clear()
    {
        _label.clear();
        _tooltip.clear();
        _valueText.clear();
        _markName.clear();
        _favoriteKey.clear();
        _value.reset();
        _range                = PropertyGridNumericRange{};
        _typeName             = hashed_string{};
        _propName             = hashed_string{};
        _handleTargetTypeName = hashed_string{};
        _nameSource           = hashed_string{};
        _enumValue            = 0;
        _key                  = 0;
        _height               = 0.0f;
        _scale                = 1.0f;
        _dragSpeed            = 0.0f;
        _rowID                = 0;
        _parentRowID          = 0;
        _ordinal              = 0;
        _elementCount         = 0;
        _depth                = 0;
        _kind                 = PropertyRowKind::Builtin;
        _child                = PropertyRowChild::None;
        _widget               = PropertyGridValueWidget::None;
        _handleState          = PropertyGridHandleState{};
        _builtinIndex         = 0;
        _bReadOnly            = SW_FALSE;
        _bDisabled            = SW_FALSE;
        _bModified            = SW_FALSE;
        _bCanReset            = SW_FALSE;
        _bMixed               = SW_FALSE;
        _bFavoriteTarget      = SW_FALSE;
        _bFavorite            = SW_FALSE;
        _bTransient           = SW_FALSE;
        _bPasteAllowed        = SW_FALSE;
        _bExpanded            = SW_FALSE;
        _bColor               = SW_FALSE;
        _bColorHDR            = SW_FALSE;
        _bAssetPath           = SW_FALSE;
        _bMultiline           = SW_FALSE;
        _bHandlePicker        = SW_FALSE;
        _bHandleUnavailable   = SW_FALSE;
        _bCanAddRemove        = SW_FALSE;
        _bRemovable           = SW_FALSE;
        _bOptional            = SW_FALSE;
    }

    PropertyGridRowVisibleRange::PropertyGridRowVisibleRange()
        : _bSkipOffscreen{ SW_TRUE }
        , _bNameSkippedRows{ SW_FALSE }
    {
    }

    PropertyGridGatherParams::PropertyGridGatherParams()
        : _bFavoritesOnly{ SW_FALSE }
        , _bModifiedOnly{ SW_FALSE }
    {
    }

    PropertyGridViewState::PropertyGridViewState()
        : _bNoMatch{ SW_FALSE }
        , _bHasRows{ SW_FALSE }
    {
    }
} // namespace sw::editor
