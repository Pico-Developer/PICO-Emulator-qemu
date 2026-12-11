#pragma once

// active=true reports user activity and holds display/system idle-sleep
// assertions. active=false replaces them with timeout leases.
void PICOSetHostUserActivityActive(bool active);

// Immediately releases all host user-activity and idle-sleep assertions.
void PICOReleaseHostIdleInhibition();
