# Known Bugs

## Memory Management
- **Map Loading Memory Leak**: There is a persistent memory leak of approximately 44 KB per map load. This memory is not being correctly retained or verified during the transition, leading to gradual exhaustion of the available pool. Investigation suggests it may be related to Hunk or Z_Malloc allocations that escape the standard cleanup routines.
