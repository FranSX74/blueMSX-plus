// blueMSX+: stands in for the openMSX header of the same name, with only
// what UnapiNet uses (compat/ is on the include path of UnapiNet.cc alone).
// Nothing is saved: the bridge keeps no state across a savestate (in openMSX
// either: connections are lost on save/load), so the template is never used.
#ifndef UNAPINET_COMPAT_SERIALIZE_HH
#define UNAPINET_COMPAT_SERIALIZE_HH

#define INSTANTIATE_SERIALIZE_METHODS(CLASS)
#define REGISTER_MSXDEVICE(CLASS, NAME)

#endif
