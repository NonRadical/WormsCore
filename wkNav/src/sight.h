//What an enemy can see of the ground a worm can get to.
//Sight lines skip across the air mesh's rectangles and only look at land pixels outside them.
#pragma once
#include <vector>

#include "air.h"

namespace Nav {

//How much work the sight lines took.
struct FSightCost {
    int Lines = 0;
    int Pixels = 0; //Land pixels looked at.
    int Rects = 0;  //Rectangles crossed in one step each.
};

//True when no land lies on the straight line between two worm positions.
//Land inside the body box around `Eye` does not count, since the worm standing there is stamped into the land.
//`Air` may be null: the line is then walked pixel by pixel, with the same answer.
bool Sees(const FMap& Map, const FAirMesh* Air, FPoint Eye, FPoint Target, FSightCost* Cost = nullptr);

//A stretch of a platform's columns that is all in view of an eye, or all out of view.
struct FExposedSpan {
    int Platform;
    int X0, X1;
    bool bSeen;
};

struct FExposure {
    std::vector<FExposedSpan> Spans; //Grouped by platform, left to right.
    int Samples = 0;
    int SeenColumns = 0, HiddenColumns = 0;
    FSightCost Cost;
};

//The ground `Reach` gets to, split by whether any of `Eyes` sees it.
//A position is tested every `Step` columns along each platform and at the ends of each reachable stretch; 1 tests every column.
FExposure Exposure(const FMap& Map, const FAirMesh* Air, const FReach& Reach, const std::vector<FPoint>& Eyes, int Step = 4);

}
