// The pause menu's CARS: every car of the game, where it is to be found, read from the game's own data as traffic picks
// it (CarManager::SelectTrafficCarModel, DistributeCarsByRating):
// - a district's traffic has the cars of its style's recycle list, each in a class by its rating (below 10 bad, below 20
//   average, below 30 good, 99 never) as many times in its class's list as the rating's last digit; the list is gone
//   round in order, so a car comes once every list's length of its class;
// - where the player is, the zone (its information, set by the district's script) gives the shares of good, bad and
//   police cars and of the gang's own car (in a gang's territory), the rest average;
// - the district's script parks cars at fixed places (PARKED_CAR_DECSET) and names each gang's car (SET_GANG_INFO);
// - jobs ask for a car by its model (IS_CHAR_IN_MODEL, CHECK_CAR_MODEL, SET_MODEL_WANTED).
// The district played is read live; the others from their files once, as named by the .seq file.
#pragma once

#include "types.hpp"

class Gang;

namespace PortCars
{
const s32 kMaxDistricts = 3;

// How a car is found in a district.
enum Way
{
    kTraffic = 1,
    kParked = 2,
    kGangCar = 4,
    kPolice = 8,
};

struct Car
{
    s32 mModel;
    // In the district played: its class in the traffic (0 bad, 1 average, 2 good, -1 none), how many times it is in
    // that class's list and the list's length; the ways it is found; the gang whose car it is; the cars parked.
    s32 mClass;
    s32 mWeight, mClassSize;
    u32 mHere;
    Gang* mpGang;
    s32 mParked;
    // The most of the traffic it is where the player is, in any zone (0 to 1).
    f32 mBest;
    // The districts it is found in, a bit each.
    u32 mDistricts;
    // Its colours as most often met here (a remap of the car_remaps palette, -1 its own): a gang's car in the gang's,
    // with its icon (the gang's arrow colour, else -1); a car only parked in the script's most used for it; else the
    // first of those the traffic picks from at random.
    s32 mRemap;
    s32 mGangIcon;
    // The colours the traffic gives it, each as likely (Car::AssignRandomRemap): its remaps, then its own (-1).
    s32 mNumColours;
    s32 mColours[16];
    // The district's jobs (PortJobs, refreshed first) that ask for it.
    s32 mNumJobs;
    s32 mJobs[6];
    // Not found here (no traffic, parking, gang or police), but this district's jobs ask for it: CARS' SPECIAL CARS.
    bool mSpecial;
    // A job that asks for it makes one in its script.
    bool mMadeByJob;
};

// Reads the cars as the pause menu opens; false in a network game or with no level.
bool Refresh();
// The district's cars: those found here by name, then the special ones by name; the others left out.
s32 Count();
const Car& Get(s32 car);
// Its name in the game's language, upper case.
bool Name(s32 car, wchar_t* pOut, s32 size);
// A model's name as Refresh read it, upper case; NULL for none (a model CARS does not list).
const wchar_t* ModelName(s32 model);
// The main districts (the .seq file's MAIN blocks), the one played (-1 on a bonus stage), their names in English.
s32 NumDistricts();
s32 District();
const wchar_t* DistrictName(s32 district);
// Where the district played's script parks it: up to max positions (blocks).
s32 ParkedAt(s32 car, f32 (*pXy)[2], s32 max);
// Its share of the traffic by where the player is, in rectangles of one share: left, top, right, bottom (blocks) and
// the share (0 to 1); up to max.
s32 Areas(s32 car, f32 (*pRects)[5], s32 max);
// Where to look for it nearest the player (blocks): the nearest place it is parked, else the nearest block where it is the
// most of the traffic around the player; false if neither.
bool Target(s32 car, f32* pX, f32* pY);
// Taken out of the traffic by the district's script now (SUPPRESS_MODEL).
bool Suppressed(s32 car);
// An emergency service's car, sent by the game: 1 the ambulance, to the dead (AmbulanceService::TryAddPatient), 2 the fire
// engine, to a burning car (Car::SpawnFire), 3 the SWAT van, a crew of it at wanted level 4 (Police: cop_level swat_4),
// 4 the FBI's car at wanted level 5, 5 the army's (its jeep with a gun, APC, tank, jeep) at 6 (Car: crew_type fbi_4,
// army_6; Police_38's roadblocks); else 0.
s32 Called(s32 car);
} // namespace PortCars
