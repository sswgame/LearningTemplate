#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Fishing/FishFragment.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, Fish, ItemFragmentRegistration::of<FishFragment>() );

    bool FishFragment::canCatch( const hashed_string& season, int32 hour, bool bRain ) const
    {
        const bool bSeason  = _season.empty() || _season == season;
        const bool bHour    = _fromHour <= hour && hour < _toHour;
        const bool bWeather = _bRainOnly == false || bRain;
        return bSeason && bHour && bWeather;
    }

    const ItemDef* FishFragment::pickItem( const ItemCatalog& items, const hashed_string& season, int32 hour, bool bRain, DeterministicRandom32& random )
    {
        // 가중치 0 은 몫이 없어 낚이는 것만 모은 목록에서 뽑는 것과 같다
        const optional<int32> index = random.pickWeightedIndex( items.getAll(), [&]( const ItemDef& item )
        {
            const FishFragment* const pFish = item.findFragment<FishFragment>();
            return pFish != nullptr && pFish->canCatch( season, hour, bRain ) ? pFish->_weight : 0.0f;
        } );
        return index.has_value() ? &items.getAll()[static_cast<size_t>( *index )] : nullptr;
    }
} // namespace sw
