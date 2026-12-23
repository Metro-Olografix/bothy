// The recursive bus lock. When it is taken from the outside, another owner may have had the bus first: busWait() is the
// moment at which test_sx1262.cpp lets things happen on the air.
#pragma once
namespace fake {
inline int busDepth = 0;
void busWait();
}
class SharedSPILock {
public:
    SharedSPILock() { if (fake::busDepth++ == 0) fake::busWait(); }
    ~SharedSPILock() { --fake::busDepth; }
    SharedSPILock(const SharedSPILock&) = delete;
    SharedSPILock& operator=(const SharedSPILock&) = delete;
    bool locked() const { return true; }
};
