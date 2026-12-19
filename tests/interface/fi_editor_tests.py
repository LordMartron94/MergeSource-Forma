"""Exercise FIDL's generated Sublime syntax and the generic Genesis language server over stdio.

Usage: fi_editor_tests.py <genesis> <fidl.gen> <fidl.mapping> <generated syntax directory>
"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

executable, grammar, mapping, generated = (Path(value).resolve() for value in sys.argv[1:5])

# The syntax is generated from the one grammar and its mapping; there is no handwritten editor grammar next to them.
syntax = (generated / 'Fidl.sublime-syntax').read_text()
assert 'scope: source.fidl' in syntax
assert 'file_extensions:\n  - fidl' in syntax
assert 'string.quoted.triple.double.fidl' in syntax
assert 'comment.block.fidl' in syntax and 'comment.line.double-slash.fidl' in syntax
assert 'keyword.declaration.module.fidl' in syntax and 'storage.type.struct.fidl' in syntax
assert 'constant.numeric.float.fidl' in syntax and 'constant.numeric.integer.hexadecimal.fidl' in syntax
assert 'BLOCK_COMMENT' in syntax and 'DOCUMENTATION' in syntax
assert not list(Path(grammar).parent.glob('sublime/*.yaml')), 'no handwritten Sublime contexts next to the grammar'
assert (generated / 'Comments (Fidl).tmPreferences').is_file()

# The tool regenerates the same syntax from copies of the two files.
with tempfile.TemporaryDirectory(prefix='fidl-syntax-') as temporary:
    root = Path(temporary)
    (root / grammar.name).write_bytes(grammar.read_bytes())
    (root / mapping.name).write_bytes(mapping.read_bytes())
    command = [str(executable), 'sublime', str(root / grammar.name), '-m', str(root / mapping.name), '-o', str(root / 'output')]
    result = subprocess.run(command, cwd=root, capture_output=True, timeout=25)
    assert result.returncode == 0, result.stderr.decode()
    assert (root / 'output/Fidl.sublime-syntax').read_text() == syntax


def packet(body):
    content = json.dumps(body).encode()
    return b'Content-Length: ' + str(len(content)).encode() + b'\r\n\r\n' + content


DEFINITIONS = ('module example;\n'
               'export type Scalar { size: 32 };\n'
               'export struct Pair { Scalar left; Scalar right; };\n'
               'export enum Mode : uint8 { A = 1, B = 2 };\n'
               'export const uint32 LIMIT = 4;\n'
               'export config Enabled : bool { default: true };\n'
               'export fn echo(Scalar value) -> (Scalar);\n'
               'export callback visit(Scalar value) -> (bool);\n'
               'export resource Handle { kind: handle };\n'
               'export variant Kind : uint8 { A = 1 };\n'
               'export alias Other Scalar;\n'
               'export opaque struct Hidden;\n'
               '"""\nmultiline "quoted" documentation\n"""\n'
               'export const uint8 LAST = 0x7F;\n'
               '/* a multiline\n   comment **/\n')
USAGE = 'module consumer;\nfrom example import {Scalar};\nexport fn consume(Scalar value) -> (Scalar);\n'
BROKEN = 'module broken;\nexport fn bad(uint32 ) -> ;\n'
UNTERMINATED = 'module unterminated;\n"""never closed\nexport const uint8 A = 1;\n'

with tempfile.TemporaryDirectory(prefix='fidl-lsp-') as temporary:
    root = Path(temporary)
    (root / 'genesis.toml').write_text('[lsp]\nwalk = false\ncache = false\n')
    documents = {'types.fidl': DEFINITIONS, 'use.fidl': USAGE, 'broken.fidl': BROKEN, 'unterminated.fidl': UNTERMINATED}
    messages = [packet({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize',
                        'params': {'rootUri': root.as_uri(), 'capabilities': {}}}),
                packet({'jsonrpc': '2.0', 'method': 'initialized', 'params': {}})]
    for name, text in documents.items():
        file = root / name
        file.write_text(text)
        messages.append(packet({'jsonrpc': '2.0', 'method': 'textDocument/didOpen',
                                'params': {'textDocument': {'uri': file.as_uri(), 'languageId': 'fidl', 'version': 1, 'text': text}}}))
    for identifier, method, document, position, extra in [
        (2, 'textDocument/documentSymbol', 'types.fidl', None, {}),
        (3, 'textDocument/definition', 'use.fidl', {'line': 2, 'character': 20}, {}),
        (4, 'textDocument/references', 'types.fidl', {'line': 1, 'character': 14}, {'context': {'includeDeclaration': True}}),
        (5, 'textDocument/rename', 'types.fidl', {'line': 1, 'character': 14}, {'newName': 'Number'}),
    ]:
        params = {'textDocument': {'uri': (root / document).as_uri()}, **extra}
        if position is not None:
            params['position'] = position
        messages.append(packet({'jsonrpc': '2.0', 'id': identifier, 'method': method, 'params': params}))
    messages.append(packet({'jsonrpc': '2.0', 'id': 6, 'method': 'shutdown', 'params': None}))
    messages.append(packet({'jsonrpc': '2.0', 'method': 'exit'}))
    process = subprocess.run([str(executable), 'lsp', f'{grammar}:{mapping}', '--config', str(root / 'genesis.toml')],
                             input=b''.join(messages), capture_output=True, timeout=25)
    assert process.returncode == 0, process.stderr.decode()
    data = process.stdout
    responses = []
    while data:
        headers, data = data.split(b'\r\n\r\n', 1)
        length = int(next(line.split(b':', 1)[1] for line in headers.split(b'\r\n') if line.lower().startswith(b'content-length:')))
        responses.append(json.loads(data[:length]))
        data = data[length:]
    replies = {response['id']: response for response in responses if 'id' in response}
    assert all('error' not in reply for reply in replies.values()), replies

    names = {(symbol['name'], symbol['kind']) for symbol in replies[2]['result']}
    expected = {('Scalar', 5), ('Pair', 23), ('Mode', 10), ('Enabled', 13), ('echo', 12), ('visit', 11),
                ('Handle', 5), ('Kind', 10), ('Other', 5), ('Hidden', 5)}
    assert expected <= names, (expected - names, names)
    # Logos names a symbol after the first token of its kind below the rule, and a constant starts with its type, so the
    # two constants of the sample (LIMIT and LAST) get no symbol. That is a limitation of the Logos mapping, which is
    # owned by Logos and is not worked around here. Asserting the absence makes the day Logos can name them visible:
    # this assertion then fails and the constants move into the expected symbols above.
    assert not {'LIMIT', 'LAST'} & {name for name, kind in names}, names
    # No type is ever reported as a declaration either: the symbols are exactly the declarations that can be named.
    assert {name for name, kind in names} == {name for name, kind in expected}, names
    assert any(location['uri'] == (root / 'types.fidl').as_uri() for location in replies[3]['result']), replies[3]
    assert any(location['uri'] == (root / 'use.fidl').as_uri() for location in replies[4]['result']), replies[4]
    assert (root / 'use.fidl').as_uri() in replies[5]['result']['changes'], replies[5]

    diagnostics = {response['params']['uri']: response['params']['diagnostics'] for response in responses
                   if response.get('method') == 'textDocument/publishDiagnostics'}
    assert diagnostics[(root / 'broken.fidl').as_uri()], diagnostics
    assert diagnostics[(root / 'unterminated.fidl').as_uri()], diagnostics
    for name in ['types.fidl', 'use.fidl']:
        assert not diagnostics.get((root / name).as_uri()), (name, diagnostics)
    assert replies[6]['result'] is None
print('FIDL syntax, diagnostics, declaration symbols, definitions, references and rename passed.')
