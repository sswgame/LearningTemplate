/**
 * @file MeshModifierParamUtil.cpp
 * @brief 패널 매개변수 편집의 순수 로직을 구현합니다 — NumberList 행 수 · 추가, 열 선언 검사, 구역 순서(목록 항목 연산은 헤더의 템플릿).
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierParamUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    bool MeshModifierParamUtil::isColumnLayoutValid( const MeshModifierParamDef& def )
    {
        if ( def._pColumn == nullptr || def._columnCount == 0 )
            return false;
        for ( uint32 index = 0; index < def._columnCount; ++index )
        {
            const MeshModifierListColumn& column = def._pColumn[index];
            if ( column._kind == MeshModifierListColumnKind::Combo && getComboItemCount( column._pComboItems ) == 0 )
                return false;
        }
        return true;
    }

    uint32 MeshModifierParamUtil::getComboItemCount( const utf8* pComboItems )
    {
        if ( pComboItems == nullptr )
            return 0;
        uint32      count = 0;
        const utf8* pItem = pComboItems;
        while ( *pItem != '\0' )
        {
            ++count;
            while ( *pItem != '\0' )
            {
                ++pItem;
            }
            ++pItem; // 이름 뒤의 '\0' 을 넘는다
        }
        return count;
    }

    size_t MeshModifierParamUtil::getRowCount( const vector<float32>& listNumber, const MeshModifierParamDef& def )
    {
        return listNumber.size() / def.getSafeStride();
    }

    void MeshModifierParamUtil::appendRow( vector<float32>& inoutListNumber, const MeshModifierParamDef& def )
    {
        const size_t stride = def.getSafeStride();
        inoutListNumber.resize( getRowCount( inoutListNumber, def ) * stride ); // 남는 원소는 버린다(저장 시 어차피 잘린다)
        inoutListNumber.insert( inoutListNumber.end(), stride, 0.0f );
    }

    bool MeshModifierParamUtil::matchesComponentHint( const GameObject& object, const utf8* pComponentHint )
    {
        if ( pComponentHint == nullptr || pComponentHint[0] == '\0' )
            return true;
        const hashed_string      hintName( pComponentHint );
        const GameObjectManager* pManager  = object.getManager();
        const TypeRegistry*      pRegistry = pManager != nullptr ? pManager->getSceneEngineSubsystems()._pTypeRegistry : nullptr;
        const TypeInfo*          pHintType = pRegistry != nullptr ? pRegistry->findType( hintName ) : nullptr;
        if ( pHintType == nullptr )
            return object.findComponentByTypeName( hintName ) != nullptr;
        bool bFound{ false };
        object.forEachComponent( [&]( Component* pComponent )
        {
            const TypeInfo* pTypeInfo = pComponent->getTypeInfo();
            if ( pTypeInfo != nullptr && pTypeInfo->isDerivedFrom( pHintType ) )
                bFound = true;
        } );
        return bFound;
    }

    void MeshModifierParamUtil::makeGroupOrder( const vector<MeshModifierParamDef>& listDef, vector<const utf8*>& outListGroup )
    {
        outListGroup.clear();
        bool bHasUngrouped = false;
        for ( const MeshModifierParamDef& def : listDef )
        {
            if ( def._pGroup == nullptr || def._pGroup[0] == '\0' )
            {
                bHasUngrouped = true;
                continue;
            }
            // 구역 이름은 정의 표의 정적 글이라 복사하지 않는다. 같은 이름의 글이 주소만 다를 수 있어(다른 번역 단위의 리터럴) 주소가 아니라 글로 견준다.
            const string_view group{ def._pGroup };
            const bool        bKnown = VectorUtil::findIf( outListGroup, [group]( const utf8* pKnown )
            { return string_view( pKnown ) == group; } ) != nullptr;
            if ( bKnown == false )
                outListGroup.push_back( def._pGroup );
        }
        if ( bHasUngrouped )
            outListGroup.insert( outListGroup.begin(), "" );
    }

    bool MeshModifierParamUtil::isInGroup( const MeshModifierParamDef& def, string_view group )
    {
        if ( def._pGroup == nullptr || def._pGroup[0] == '\0' )
            return group.empty();
        return string_view( def._pGroup ) == group;
    }
} // namespace sw::editor
