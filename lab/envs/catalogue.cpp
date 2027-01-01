// jahlab — THE CATALOGUE (LAB-1 stage 2): every environment, in the spec's order. `jahlab --env-list` prints it.
#include "env.h"

namespace lab {
namespace envs {

Env atomStreet();
Env atomArcade();
Env atomForest();
Env atomOcclusion();
Env atomSmall();
Env atomFlat();
Env photonRoom();
Env photonRoomLight();
Env photonCourt();
Env photonGlass();
Env photonSealed();
Env photonRamp();
Env photonShells();
Env photonRoof();
Env photonRough();
Env photonPane();
Env photonRoughNm();
Env photonFirefly();
Env photonGlint();
Env photonArea();
Env photonContact();
Env photonFurnace();
Env photonSeam();
Env flatMirror();
Env mirrorHold();
Env decodeEmitter();

const std::vector<Env> &catalogue()
{
    static const std::vector<Env> c = { atomStreet(), atomArcade(), atomForest(), atomOcclusion(),
                                        atomSmall(),  atomFlat(),   photonRoom(), photonRoomLight(), photonCourt(),
                                        photonGlass(), photonPane(), photonSealed(), photonRamp(), photonShells(), photonRoof(), photonRough(),
                                        photonRoughNm(), photonFirefly(), photonGlint(),
                                        photonArea(), photonContact(), photonFurnace(), photonSeam(), flatMirror(),
                                        mirrorHold(), decodeEmitter() };
    return c;
}

}   // namespace envs
}   // namespace lab
