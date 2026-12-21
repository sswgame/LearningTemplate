#include "pch.h"

#include "Engine/Presentation/UIViewModel.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    bool UIViewModel::setRatio( float32& inoutField, float32 ratio, const hashed_string& field )
    {
        return setField( inoutField, MathUtil::saturate( ratio ), field );
    }

    UIViewModel::UIViewModel()
        : _listFieldChange{}
        , _changeSerial{ 0 }
        , _onDestroyed{}
    {
    }

    UIViewModel::~UIViewModel()
    {
        // 묶인 화면이 남아 있으면 이 뷰모델을 해제하게 한다. 관찰자가 알림 안에서 구독을 풀어도 된다(`MulticastDelegate::broadcast` 가 해제를 미룬다).
        _onDestroyed.broadcast( *this );
    }

    const TypeInfo* UIViewModel::getTypeInfo() const
    {
        return StaticType();
    }

    void UIViewModel::notifyFieldChanged( const hashed_string& field )
    {
        ++_changeSerial;
        for ( FieldChange& change : _listFieldChange )
        {
            if ( change._field == field )
            {
                change._serial = _changeSerial;
                return;
            }
        }
        _listFieldChange.push_back( FieldChange{ field, _changeSerial } );
    }

    uint64 UIViewModel::findFieldChangeSerial( const hashed_string& field ) const
    {
        for ( const FieldChange& change : _listFieldChange )
        {
            if ( change._field == field )
                return change._serial;
        }
        return 0;
    }

} // namespace sw
