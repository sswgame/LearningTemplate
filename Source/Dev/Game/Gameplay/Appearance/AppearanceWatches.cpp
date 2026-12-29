/**
 * @file AppearanceWatches.cpp
 * @brief 외형의 자동화 감시 값(`Appearance.MergedCharacters` · 꾸미기 시나리오의 `Value` · `SocketOffset` · `SlotPartOffset` · `PartRigOutput` ·
 *        `PartMaterial` · `HiddenBy` · `BakedMeshHits` · `BakedMeshEntries`)입니다.
 * @details 반사 감시 값(`FUNCTION( Watch )`)으로 옮기지 않은 것만 남았다. `MergedCharacters` 는 씬 전체를 돌고, `BakedMeshHits` · `BakedMeshEntries` 는 .cpp 안 캐시 표의
 *          개발 전용 수(배포는 0)라 형식 이름으로 찾을 인스턴스가 없다. key 를 받는 나머지는 겹친 key(`<칸>.<x|y|z>` · `<부품>.<노드>.<출력>`)를 풀거나
 *          캐릭터 기준 거리 · 스키마 정규화처럼 감시 값만 쓰는 계산을 한다. 런타임에 개발 전용 계산을 들이지 않으려고 여기 둔다.
 *          `Preset` · `MergedSections` · `AssembleCount` · `Idle` · `PartCount` · `SurfaceChannel` · `SlotItem` 은 `CharacterAppearanceComponent` 의 FUNCTION( Watch ) 다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceMeshPart.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"

namespace sw
{
    namespace
    {
        struct AppearanceWatchesInternal
        {
            /** @brief 씬에서 부품을 몸 메시 하나로 합친 외형 수입니다. 합친 캐릭터를 재는 부하 시나리오가 합치기 경로를 탔는지 본다. */
            [[nodiscard]] static bool tryGetMergedCharacters( const SceneIterationKey& key, const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                uint32 merged = 0;
                pManager->forEachComponentOfType<CharacterAppearanceComponent>( key, [&merged]( const CharacterAppearanceComponent* pAppearance )
                {
                    if ( pAppearance->getMergedSectionCount() > 0 )
                        ++merged;
                } );
                outValue = static_cast<float64>( merged );
                return true;
            }

            /**
             * @brief 주인의 부품(@p query 의 key — `<주인>.<부품>`, 예: `Outfit.Pauldron` · `Hair.Hair`)을 숨긴 규칙 id 입니다. 보이면 `(visible)`, 해석에 없으면(입지 않음) `(absent)` 입니다.
             * @details 여러 규칙이 같은 부품을 숨기면 우선순위가 가장 높은 규칙이다(`ResolvedAppearance::findHidingRule`) — 하나를 벗으면 남은 규칙으로 바뀌는지 본다.
             */
            [[nodiscard]] static bool tryGetHiddenBy( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterAppearanceComponent* pAppearance = query.findTargetComponent<CharacterAppearanceComponent>( outValue );
                if ( pAppearance == nullptr )
                    return false;
                string_view ownerText;
                string_view partText;
                if ( StringUtil::trySplitOnce( query._key, '.', ownerText, partText ) == false )
                {
                    outValue.setText( "key must be '<owner>.<part>'" );
                    return false;
                }
                const ResolvedAppearance& resolved = pAppearance->getResolvedAppearance();
                const hashed_string       owner( ownerText );
                const hashed_string       part( partText );
                const hashed_string       rule = resolved.findHidingRule( owner, part );
                if ( rule.empty() == false )
                    outValue.setText( rule.c_str() );
                else
                    outValue.setText( resolved.findPart( owner, part ) != nullptr ? "(visible)" : "(absent)" );
                return true;
            }

            /** @brief `<이름>.<x|y|z>` 를 이름과 축 번호로 나눕니다. 축이 없으면 false 입니다. 소켓 이름에는 점이 있어(`MainHand.Muzzle`) 마지막 점으로 나눈다. */
            [[nodiscard]] static bool splitAxisKey( string_view key, string_view& outName, uint32& outAxis )
            {
                const size_t dot = key.rfind( '.' );
                if ( dot == string_view::npos || dot + 2 != key.size() )
                    return false;
                const utf8 axis = key[dot + 1];
                outAxis         = axis == 'x' ? 0u : ( axis == 'y' ? 1u : ( axis == 'z' ? 2u : 3u ) );
                outName         = key.substr( 0, dot );
                return outAxis < 3u;
            }

            /** @brief @p position 에서 캐릭터 자리를 뺀 축 성분입니다(월드 축, 미터). 캐릭터가 어디 놓여도 몸 기준의 거리로 견준다. */
            [[nodiscard]] static bool setOffsetAxis( const CharacterAppearanceComponent& appearance, const float3& position, uint32 axis, AutomationWatchValue& outValue )
            {
                const SceneComponent* pRoot = appearance.findOwnerScene();
                if ( pRoot == nullptr )
                {
                    outValue.setText( "the character has no transform" );
                    return false;
                }
                const float3  offset = position - pRoot->getWorldPosition();
                const float32 value  = axis == 0u ? offset._x : ( axis == 1u ? offset._y : offset._z );
                outValue.setNumber( value );
                return true;
            }

            /**
             * @brief 부품(@p query 의 key — `<부품>.<노드>.<출력>`, 예: `Hair.Hair.speed`)이 단 리그 노드의 출력입니다. 스프링 머리카락 · 망토가 교체 뒤 튀는지(`speed`) · 쉬는지(`offset`) 본다.
             * @details 부품 오브젝트는 캐릭터마다 같은 이름이라 이름으로 찾지 않고 캐릭터의 외형에서 찾는다(`findPartObject`).
             */
            [[nodiscard]] static bool tryGetPartRigOutput( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterAppearanceComponent* pAppearance = query.findTargetComponent<CharacterAppearanceComponent>( outValue );
                if ( pAppearance == nullptr )
                    return false;
                string_view partName;
                string_view rest;
                string_view nodeName;
                string_view outputName;
                const bool  bThreeNames = StringUtil::trySplitOnce( query._key, '.', partName, rest ) && StringUtil::trySplitOnce( rest, '.', nodeName, outputName ) && partName.empty() == false &&
                                          nodeName.empty() == false && outputName.empty() == false;
                if ( bThreeNames == false )
                {
                    outValue.setText( "key must be '<part>.<node>.<output>'" );
                    return false;
                }
                const GameObjectManager*     pManager = query._pManager;
                const GameObject*            pPart    = pManager != nullptr ? pManager->resolveGameObject( pAppearance->findPartObject( hashed_string( partName ) ) ) : nullptr;
                const PoseModifierComponent* pRig     = pPart != nullptr ? pPart->getComponent<PoseModifierComponent>() : nullptr;
                if ( pRig == nullptr )
                {
                    outValue.setText( pPart == nullptr ? "no spawned part of that name" : "that part has no rig (PoseModifierComponent)" );
                    return false;
                }
                float32 value = 0.0f;
                if ( pRig->tryGetNodeOutputValue( hashed_string( nodeName ), hashed_string( outputName ), value ) == false )
                {
                    outValue.setText( pRig->isRigReady() ? "that rig node output is missing" : "the part rig is not bound yet" );
                    return false;
                }
                outValue.setNumber( value );
                return true;
            }

            /** @brief 소켓(@p query 의 key — `<소켓>.<x|y|z>`, 예: `Helmet.y` · `MainHand.Muzzle.x`)의 월드 자리에서 캐릭터 자리를 뺀 성분입니다(지난 프레임 포즈). 체형이 본을 옮기면 따라 바뀐다. */
            [[nodiscard]] static bool tryGetSocketOffset( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterAppearanceComponent* pAppearance = query.findTargetComponent<CharacterAppearanceComponent>( outValue );
                string_view                         name;
                uint32                              axis = 0;
                if ( pAppearance == nullptr )
                    return false;
                if ( splitAxisKey( query._key, name, axis ) == false )
                {
                    outValue.setText( "key must be '<socket>.<x|y|z>'" );
                    return false;
                }
                float4x4 world;
                if ( pAppearance->tryGetSocketWorldTransform( hashed_string( name ), world ) == false )
                {
                    outValue.setText( "no such socket in the assembled appearance" );
                    return false;
                }
                return setOffsetAxis( *pAppearance, world.getTranslation(), axis, outValue );
            }

            /** @brief 칸(@p query 의 key — `<칸>.<x|y|z>`, 예: `MainHand.x`)에 소켓으로 붙인 첫 부품 오브젝트의 월드 자리에서 캐릭터 자리를 뺀 성분입니다. 부품이 소켓을 따라왔는지 본다. */
            [[nodiscard]] static bool tryGetSlotPartOffset( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterAppearanceComponent* pAppearance = query.findTargetComponent<CharacterAppearanceComponent>( outValue );
                string_view                         slot;
                uint32                              axis = 0;
                if ( pAppearance == nullptr )
                    return false;
                if ( splitAxisKey( query._key, slot, axis ) == false )
                {
                    outValue.setText( "key must be '<slot>.<x|y|z>'" );
                    return false;
                }
                const GameObjectHandle handle = pAppearance->findSlotPartObject( hashed_string( slot ) );
                const GameObject*      pPart  = query._pManager != nullptr ? query._pManager->resolveGameObject( handle ) : nullptr;
                const SceneComponent*  pRoot  = pPart != nullptr ? pPart->getPrimarySceneComponent() : nullptr;
                if ( pRoot == nullptr )
                {
                    outValue.setText( "the slot has no socket part object" );
                    return false;
                }
                return setOffsetAxis( *pAppearance, pRoot->getWorldPosition(), axis, outValue );
            }

            /**
             * @brief 지금 입히려는 꾸미기 값(@p query 의 key — 매개변수, 색은 `<이름>.<r|g|b|a>`)을 스키마로 맞춘 값입니다. 슬라이더 · 색 성분은 수, 고르기 · 부착은 항목 이름입니다.
             * @details 정하지 않은 매개변수는 스키마 기본값이다(정규화 — 해석기가 쓰는 값과 같다). 저장 · 불러오기 왕복이 값을 지켰는지 본다.
             */
            [[nodiscard]] static bool tryGetValue( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterAppearanceComponent* pAppearance = query.findTargetComponent<CharacterAppearanceComponent>( outValue );
                if ( pAppearance == nullptr )
                    return false;
                const AppearanceDatabase* pDatabase = pAppearance->findDatabase();
                if ( pDatabase == nullptr )
                {
                    outValue.setText( "no AppearanceDatabase" );
                    return false;
                }
                AppearanceSelection selection;
                pAppearance->captureSelection( selection );
                const CustomizationSchemaDef* pSchema = pDatabase->getSchemas().findSchema( selection._schema );
                string_view                   name    = query._key;
                uint32                        channel = 4u; // 색 성분을 적지 않았다
                const size_t                  dot     = name.rfind( '.' );
                if ( dot != string_view::npos && dot + 2 == name.size() )
                {
                    const utf8 suffix = name[dot + 1];
                    channel           = suffix == 'r' ? 0u : ( suffix == 'g' ? 1u : ( suffix == 'b' ? 2u : ( suffix == 'a' ? 3u : 4u ) ) );
                    name              = channel < 4u ? name.substr( 0, dot ) : name;
                }
                const CustomizationParamDef* pParam = pSchema != nullptr ? pSchema->findParameter( hashed_string( name ) ) : nullptr;
                if ( pParam == nullptr )
                {
                    outValue.setText( "the appearance schema has no such parameter" );
                    return false;
                }
                CustomizationValueSet normalized;
                (void)pSchema->normalize( selection._customization, normalized, nullptr ); // 더 새 판이면 기본값 — 감시 값은 그대로 읽는다
                const CustomizationValue* pValue = normalized.findValue( pParam->_name );
                if ( pValue == nullptr )
                {
                    outValue.setText( "the parameter is off (its condition does not hold)" );
                    return false;
                }
                const int32 componentCount = CustomizationValueTypeInfo::find( pParam->_type )._componentCount;
                if ( componentCount == 0 )
                {
                    outValue.setText( pValue->_option.c_str() );
                    return true;
                }
                const bool bColor = componentCount > 1;
                if ( bColor != ( channel < 4u ) )
                {
                    outValue.setText( bColor ? "a colour needs a channel key '<name>.<r|g|b|a>'" : "only a colour takes a channel" );
                    return false;
                }
                const float4& number = pValue->_number;
                const float32 value  = channel == 1u ? number._y : ( channel == 2u ? number._z : ( channel == 3u ? number._w : number._x ) );
                outValue.setNumber( value );
                return true;
            }

            /** @brief 피부 층(@p query 의 key — `count`, 또는 `<층>.<u|v|size|angle>`)입니다. 지금 입히려는 선택의 배치를 읽습니다. */
            [[nodiscard]] static bool tryGetSkinLayer( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterAppearanceComponent* pAppearance = query.findTargetComponent<CharacterAppearanceComponent>( outValue );
                if ( pAppearance == nullptr )
                    return false;
                AppearanceSelection selection;
                pAppearance->captureSelection( selection );
                if ( query._key == "count" )
                {
                    outValue.setNumber( static_cast<float64>( selection._listSkinLayer.size() ) );
                    return true;
                }
                string_view layerName;
                string_view field;
                if ( StringUtil::trySplitOnce( query._key, '.', layerName, field ) == false )
                {
                    outValue.setText( "key must be 'count' or '<layer>.<u|v|size|angle>'" );
                    return false;
                }
                const SkinLayerValue* pValue = VectorUtil::findBy<&SkinLayerValue::_layer>( selection._listSkinLayer, hashed_string( layerName ) );
                if ( pValue == nullptr )
                {
                    outValue.setText( "(absent)" );
                    return true;
                }
                const bool    bU     = field == "u";
                const bool    bV     = field == "v";
                const bool    bSize  = field == "size";
                const bool    bAngle = field == "angle";
                const float32 value  = bU ? pValue->_offset._x : ( bV ? pValue->_offset._y : ( bSize ? pValue->_scale._x : pValue->_rotation.degrees() ) );
                const bool    bKnown = bU || bV || bSize || bAngle;
                if ( bKnown )
                    outValue.setNumber( value );
                else
                    outValue.setText( "unknown skin layer field" );
                return bKnown;
            }

            /**
             * @brief 칸(@p query 의 key — `<칸>.<매개변수>`, 예: `Head._color`)에 소켓으로 붙인 첫 부품의 머티리얼 인스턴스가 지금 가진 그 매개변수의 글입니다(덮어쓰지 않았으면 머티리얼의 값).
             * @details 염색이 실제 부품 인스턴스에 닿았는지 본다 — 같은 아이템을 입은 두 캐릭터 · 풀에서 다시 꺼낸 부품이 앞 인스턴스의 색을 남기지 않는지(`sameAs` · `differsFrom`).
             */
            [[nodiscard]] static bool tryGetPartMaterial( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterAppearanceComponent* pAppearance = query.findTargetComponent<CharacterAppearanceComponent>( outValue );
                if ( pAppearance == nullptr )
                    return false;
                string_view slot;
                string_view parameter;
                if ( StringUtil::trySplitOnce( query._key, '.', slot, parameter ) == false )
                {
                    outValue.setText( "key must be '<slot>.<material parameter>'" );
                    return false;
                }
                const GameObjectHandle  handle    = pAppearance->findSlotPartObject( hashed_string( slot ) );
                const GameObject*       pPart     = query._pManager != nullptr ? query._pManager->resolveGameObject( handle ) : nullptr;
                const MeshComponent*    pMesh     = pPart != nullptr ? pPart->getComponent<MeshComponent>() : nullptr;
                const MaterialInstance* pInstance = pMesh != nullptr ? pMesh->getMaterialInstance().get() : nullptr;
                string                  text;
                if ( pInstance == nullptr || pInstance->tryGetParameter( hashed_string( parameter ), text ) == false )
                {
                    outValue.setText( "the slot has no part with a material instance holding that parameter" );
                    return false;
                }
                outValue.setText( text.c_str() );
                return true;
            }

            /** @brief 구운 · 합친 메시 캐시가 내준 찾기 수(누적)입니다 — 같은 차림으로 되돌리면 오른다. */
            [[nodiscard]] static bool tryGetBakedMeshHits( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                // 캐시는 씬이 아니라 GameFramework 모듈 서브시스템이 쥔다
                outValue = static_cast<float64>( AppearanceBakedMeshCache::readCounters()._hitCount );
                return true;
            }
            /** @brief 캐시가 지금 쥔 차림 수입니다 — 교체를 반복해도 차림 수만큼에서 멈춰야 한다(새지 않음). */
            [[nodiscard]] static bool tryGetBakedMeshEntries( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( AppearanceBakedMeshCache::readCounters()._entryCount );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_SCENE_WATCH( appearanceMergedCharacters, "Appearance.MergedCharacters", "Appearances in the scene whose parts are merged into the body mesh",
                               &AppearanceWatchesInternal::tryGetMergedCharacters, Simulation );
    SW_AUTOMATION_QUERY_WATCH( appearanceHiddenBy, "Appearance.HiddenBy", "Rule that hid the part named by key '<owner>.<part>' ('(visible)' when shown, '(absent)' when not worn)",
                               &AppearanceWatchesInternal::tryGetHiddenBy, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( appearanceValue, "Appearance.Value", "Normalized customization value named key (a colour takes '<name>.<r|g|b|a>'); options read as text",
                               &AppearanceWatchesInternal::tryGetValue, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( appearanceSkinLayer, "Appearance.SkinLayer", "Placed skin layers of the appearance, key 'count' or '<layer>.<u|v|size|angle>' ('(absent)' when not placed)",
                               &AppearanceWatchesInternal::tryGetSkinLayer, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( appearanceSocketOffset, "Appearance.SocketOffset", "World offset from the character to the socket named by key '<socket>.<x|y|z>' (last frame's pose)",
                               &AppearanceWatchesInternal::tryGetSocketOffset, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( appearanceSlotPartOffset, "Appearance.SlotPartOffset", "World offset from the character to the first socket part of the slot named by key '<slot>.<x|y|z>'",
                               &AppearanceWatchesInternal::tryGetSlotPartOffset, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( appearancePartRigOutput, "Appearance.PartRigOutput", "Rig node output of the spawned part named in key '<part>.<node>.<output>' (spring hair: Hair.Hair.speed)",
                               &AppearanceWatchesInternal::tryGetPartRigOutput, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( appearancePartMaterial, "Appearance.PartMaterial", "Material instance parameter of the slot's first socket part, key '<slot>.<parameter>' (as text)",
                               &AppearanceWatchesInternal::tryGetPartMaterial, true, true, Simulation );
    SW_AUTOMATION_WATCH( appearanceBakedMeshHits, "Appearance.BakedMeshHits", "Baked or merged appearance mesh lookups the cache served (cumulative)",
                         &AppearanceWatchesInternal::tryGetBakedMeshHits, Simulation );
    SW_AUTOMATION_WATCH( appearanceBakedMeshEntries, "Appearance.BakedMeshEntries", "Outfits the baked appearance mesh cache holds now", &AppearanceWatchesInternal::tryGetBakedMeshEntries, Simulation );
} // namespace sw
