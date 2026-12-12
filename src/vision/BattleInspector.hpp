#pragma once

#include "core/AdbController.hpp"
#include "core/Randomizer.hpp"
#include "tactical/GameState.hpp"
#include "vision/BattlePerception.hpp"
#include "vision/IOcrEngine.hpp"
#include "vision/ScreenDetector.hpp"

namespace tgbot {

class BattleInspector {
public:
    CharacterDetailsSnapshot inspectUnitAtTrunk(AdbController& adb,
                                                const ScreenDetector& detector,
                                                IOcrEngine* ocr,
                                                Randomizer& rng,
                                                const BattlePerception& perception,
                                                const UnitState& unit,
                                                bool autoCatalogUnknownBuffs = true) const;
};

}
