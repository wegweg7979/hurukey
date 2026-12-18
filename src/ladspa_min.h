/* ladspa_min.h - minimal, ABI-compatible LADSPA 1.1 declarations.
 * Vendored so the project builds without ladspa-devel installed.
 * Struct layout matches the reference ladspa.h exactly.
 */
#ifndef LADSPA_MIN_H
#define LADSPA_MIN_H

typedef float LADSPA_Data;
typedef int LADSPA_Properties;
/* NOTE: 32-bit on purpose. Fedora's LADSPA plugins (and PipeWire's
 * filter-graph host) use 32-bit port/hint descriptors; using `unsigned long`
 * makes the host read every second slot and mis-map ports. */
typedef int LADSPA_PortDescriptor;
typedef int LADSPA_PortRangeHintDescriptor;
typedef int LADSPA_PortCount;
typedef void *LADSPA_Handle;

/* properties */
#define LADSPA_PROPERTY_REALTIME     0x1
#define LADSPA_PROPERTY_INPLACE_BROKEN 0x2
#define LADSPA_PROPERTY_HARD_RT_CAPABLE 0x4

/* port descriptor bits */
#define LADSPA_IS_PORT_INPUT(x)  (((x) & 0x1) != 0)
#define LADSPA_IS_PORT_OUTPUT(x) (((x) & 0x2) != 0)
#define LADSPA_IS_PORT_CONTROL(x) (((x) & 0x4) != 0)
#define LADSPA_IS_PORT_AUDIO(x)  (((x) & 0x8) != 0)

#define LADSPA_PORT_INPUT   0x1
#define LADSPA_PORT_OUTPUT  0x2
#define LADSPA_PORT_CONTROL 0x4
#define LADSPA_PORT_AUDIO   0x8

/* range hints */
#define LADSPA_HINT_BOUNDED_BELOW   0x1
#define LADSPA_HINT_BOUNDED_ABOVE   0x2
#define LADSPA_HINT_TOGGLED         0x4
#define LADSPA_HINT_SAMPLE_RATE     0x8
#define LADSPA_HINT_LOGARITHMIC     0x10
#define LADSPA_HINT_INTEGER         0x20
#define LADSPA_HINT_DEFAULT_MASK    0x3C0
#define LADSPA_HINT_DEFAULT_0       0x40
#define LADSPA_HINT_DEFAULT_1       0x80
#define LADSPA_HINT_DEFAULT_100     0xC0
#define LADSPA_HINT_DEFAULT_440     0x100
#define LADSPA_HINT_DEFAULT_44100   0x140
#define LADSPA_HINT_DEFAULT_48000   0x180
#define LADSPA_HINT_DEFAULT_LOW     0x1C0
#define LADSPA_HINT_DEFAULT_MIDDLE  0x200
#define LADSPA_HINT_DEFAULT_HIGH    0x240
#define LADSPA_HINT_DEFAULT_MINIMUM 0x280
#define LADSPA_HINT_DEFAULT_MAXIMUM 0x2C0

typedef struct _LADSPA_PortRangeHint {
    LADSPA_PortRangeHintDescriptor HintDescriptor;
    LADSPA_Data LowerBound;
    LADSPA_Data UpperBound;
} LADSPA_PortRangeHint;

typedef struct _LADSPA_Descriptor LADSPA_Descriptor;

struct _LADSPA_Descriptor {
    unsigned long UniqueID;
    const char *Label;
    LADSPA_Properties Properties;
    const char *Name;
    const char *Maker;
    const char *Copyright;
    LADSPA_PortCount PortCount;
    const LADSPA_PortDescriptor *PortDescriptors;
    const char **PortNames;
    const LADSPA_PortRangeHint *PortRangeHints;
    void *ImplementationData;
    LADSPA_Handle (*instantiate)(const LADSPA_Descriptor *Descriptor, unsigned long SampleRate);
    void (*connect_port)(LADSPA_Handle Instance, unsigned long Port, LADSPA_Data *DataLocation);
    void (*activate)(LADSPA_Handle Instance);
    void (*run)(LADSPA_Handle Instance, unsigned long SampleCount);
    void (*run_adding)(LADSPA_Handle Instance, unsigned long SampleCount);
    void (*set_run_adding_gain)(LADSPA_Handle Instance, LADSPA_Data Gain);
    void (*deactivate)(LADSPA_Handle Instance);
    void (*cleanup)(LADSPA_Handle Instance);
};

#endif
