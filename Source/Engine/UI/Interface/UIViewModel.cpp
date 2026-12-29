#include "pch.h"

#include "Engine/UI/Interface/UIViewModel.h"

#include "Core/Log/FatalFormat.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    bool UIViewModel::setRatio( float32& inoutField, float32 ratio )
    {
        return set( inoutField, MathUtil::saturate( ratio ) );
    }

    bool UIViewModel::setCeil( int32& inoutField, float32 value )
    {
        return set( inoutField, MathUtil::roundToIntClamped<int32>( MathUtil::ceil( MathUtil::max( 0.0f, value ) ) ) );
    }

    const hashed_string& UIViewModel::requireFieldName( const void* pField ) const
    {
        // 칸의 자리는 객체 처음부터 잰다. 상속이 하나라 기반과 파생의 시작 주소가 같고, 생성 코드의 오프셋도 그 주소 기준이다.
        const size_t offset = static_cast<size_t>( static_cast<const uint8*>( pField ) - reinterpret_cast<const uint8*>( this ) );
        for ( const PropertyInfo& property : getTypeInfo()->getProperties() )
        {
            if ( property._bIsBitField == SW_FALSE && property.getOffset() == offset )
                return property._name;
        }
        FatalFormat::reportFatalError( "%# 의 set 이 받은 칸(오프셋 %#)은 PROPERTY 멤버가 아니다 - 알릴 이름이 없다", getTypeInfo()->_name.c_str(), offset );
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
