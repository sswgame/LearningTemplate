/**
 * @file CharacterLookState.h
 * @brief 캐릭터 개체 하나가 남에게 보이는 모습입니다: 굴린 크기 · 외형 씨앗 · 입은 장비. 복제 상태(`PROPERTY( Replicated )`)가 칸 하나로 품습니다.
 * @details 누구인지(카탈로그 · 캐릭터 id)는 싣지 않는다. 이름 형식은 복제 스키마에 실을 수 없고, 보통은 받는 쪽도 같은 씬의 목록으로 안다.
 *          클라이언트는 다시 굴리지 않는다 — 받은 값으로 `makeRecord` 를 세우고, 몸이 시작한 뒤 `wearOn` 으로 입힌다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ReadLimits.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CharacterDef;
    struct CharacterRecord;

    class CharacterCatalog;
    class GameObject;

    /** @brief 입은 장비 한 칸입니다. 이름 글 대신 내용 해시(`hashed_string::getHash`)라 짧고, 받는 쪽이 모르는 이름을 이름 표에 더하지 않습니다. */
    REFLECT()
    struct SW_GAME_API CharacterWornItem
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _slotHash{ 0 };
        PROPERTY()
        uint32 _itemHash{ 0 };

        bool operator==( const CharacterWornItem& other ) const { return _slotHash == other._slotHash && _itemHash == other._itemHash; }
        bool operator!=( const CharacterWornItem& other ) const { return ( *this == other ) == false; }
    };

    /** @brief 파일 머리말의 모습입니다. 배율은 캡슐 크기라 서버와 비트까지 같게 양자화하지 않습니다. */
    REFLECT()
    struct SW_GAME_API CharacterLookState
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _seed{ 0 }; ///< 외형 변주가 쓰는 개체 씨앗
        PROPERTY( Min = 0.1, Max = 10.0 )
        float32 _scale{ 1.0f };
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<CharacterWornItem> _listWorn{}; ///< 낀 칸만. 장비칸 수에 상한을 두지 않는다 — 스냅샷은 바뀐 칸만 싣고, 크면 나눠 보낸다(`NetLargeStateBody`)

        /**
         * @brief 몸 @p body 의 지금 모습입니다. 시작하기 전의 몸은 장비가 비어 있습니다.
         * @details shortcut: 장비는 어느 아이템인지만 담는다. 염색 · 끼운 것처럼 개체마다 다른 값을 남에게 보여야 하면 `CharacterWornItem` 에 칸을 더한다.
         */
        static CharacterLookState capture( const GameObject& body );
        /** @brief 이 모습의 개체를 세울 기록입니다(`CharacterRecord::spawn`). 장비는 몸이 시작한 뒤 `wearOn` 이 입힙니다. */
        CharacterRecord makeRecord( const AssetRef<CharacterCatalog>& catalog, const CatalogKey<CharacterDef>& characterID ) const;
        /** @brief 복제된 몸 @p body 의 차림을 이 모습으로 통째로 바꿉니다. 장비 컴포넌트가 아직 시작하지 않았으면 false 이고 다음 프레임에 다시 부릅니다. */
        [[nodiscard]] bool wearOn( GameObject& body ) const;
    };
} // namespace sw
