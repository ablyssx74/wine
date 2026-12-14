#!/usr/bin/env python3
"""The C++ classes HaiWay is written against, from a Wayland protocol file (what X547's patched wayland-scanner makes
with server-header-cpp and private-code-cpp):  gen-cpp.py protocol.xml out/Name

One class per interface: a virtual Handle<Request>() for each request, a Send<Event>() for each event, and the enums
as <enum><Entry> constants."""
import sys
import xml.etree.ElementTree as ET


def camel(name):
    return ''.join(part[:1].upper() + part[1:] for part in name.split('_'))


def lower_first(name):
    return name[:1].lower() + name[1:]


CTYPE = {'int': 'int32_t', 'uint': 'uint32_t', 'fixed': 'wl_fixed_t', 'string': 'const char *',
         'object': 'struct wl_resource *', 'new_id': 'uint32_t', 'array': 'struct wl_array *', 'fd': 'int32_t'}
FIELD = {'int': 'i', 'uint': 'u', 'fixed': 'f', 'string': 's', 'object': 'o', 'new_id': 'n', 'array': 'a', 'fd': 'h'}


def decl(kind, name):
    t = CTYPE[kind]
    return t + name if t.endswith('*') else t + ' ' + name


def main(xml, out):
    base = out.rsplit('/', 1)[-1]
    header = ['#pragma once', '#include <stdint.h>', '#include <wayland-server-core.h>', '#include "WlResource.h"', '']
    code = ['#include "%s.h"' % base, '']
    for iface in ET.parse(xml).getroot().findall('interface'):
        name = iface.get('name')
        if name in ('wl_display', 'wl_registry'):
            continue        # libwayland's own
        cls = camel(name)
        header += ['extern "C" const struct wl_interface %s_interface;' % name, '',
                   'class %s: public WlResource {' % cls, 'public:']
        for enum in iface.findall('enum'):
            prefix = lower_first(camel(enum.get('name')))
            header.append('\tenum %s {' % camel(enum.get('name')))
            header += ['\t\t%s%s = %s,' % (prefix, camel(e.get('name')), e.get('value')) for e in enum.findall('entry')]
            header.append('\t};')
        header += ['\tconst struct wl_interface *Interface() const override;',
                   '\tint Dispatch(uint32_t opcode, const struct wl_message *message, union wl_argument *args) override;']
        cases = []
        for opcode, request in enumerate(iface.findall('request')):
            params, values = [], []
            for index, arg in enumerate(request.findall('arg')):
                kind = arg.get('type')
                value = 'args[%d].%s' % (index, FIELD[kind])
                if kind == 'object':
                    value = '(struct wl_resource *)' + value
                params.append(decl(kind, arg.get('name')))
                values.append(value)
            method = 'Handle' + camel(request.get('name'))
            body = '{Destroy();}' if request.get('type') == 'destructor' else '{}'
            header.append('\tvirtual void %s(%s) %s' % (method, ', '.join(params), body))
            cases.append('\tcase %d: %s(%s); return 0;' % (opcode, method, ', '.join(values)))
        for opcode, event in enumerate(iface.findall('event')):
            params, values = [], []
            for arg in event.findall('arg'):
                kind = arg.get('type')
                # an object the event creates is made by the caller and passed as a resource
                params.append(decl('object' if kind == 'new_id' else kind, arg.get('name')))
                values.append(arg.get('name'))
            method = 'Send' + camel(event.get('name'))
            header.append('\tvoid %s(%s);' % (method, ', '.join(params)))
            guard = '\tif (ToResource() == NULL || Version() < %s) return;' % event.get('since', '1')
            code += ['void %s::%s(%s)' % (cls, method, ', '.join(params)), '{', guard,
                     '\twl_resource_post_event(%s);' % ', '.join(['ToResource()', str(opcode)] + values), '}', '']
        header += ['};', '']
        code += ['const struct wl_interface *%s::Interface() const {return &%s_interface;}' % (cls, name), '',
                 'int %s::Dispatch(uint32_t opcode, const struct wl_message *message, union wl_argument *args)' % cls,
                 '{', '\tswitch (opcode) {'] + cases + ['\tdefault: return -1;', '\t}', '}', '']
    with open(out + '.h', 'w') as f:
        f.write('\n'.join(header) + '\n')
    with open(out + '.cpp', 'w') as f:
        f.write('\n'.join(code) + '\n')


main(sys.argv[1], sys.argv[2])
