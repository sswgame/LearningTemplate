#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/Client/MaterialTintTable.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"

namespace sw
{
    const shared_ptr<MaterialInstance>& MaterialTintTable::find( int32 index ) const
    {
        static const shared_ptr<MaterialInstance> kNoInstance{};
        if ( VectorUtil::isValidIndex( _listInstance, index ) == false )
            return kNoInstance;
        return _listInstance.data()[index]; // 뷰가 워커에서 부른다. 컨테이너 인덱스 대신 포인터로 읽는다
    }
} // namespace sw
