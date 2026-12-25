import unittest

from scripts.generate_plugin import _request_schema


class RequestSchemaTest(unittest.TestCase):
    def test_record_enums_fill_only_missing_constraints(self):
        request = {'type': 'object', 'required': ['name'], 'properties': {
            'name': {'type': 'string'},
            'status': {'type': 'string', 'nullable': True},
            'kind': {'type': 'string', 'enum': ['a']}}}
        record = {'required': ['payment'], 'properties': {
            'status': {'type': 'string', 'enum': ['active']},
            'kind': {'type': 'string', 'enum': ['a', 'b']},
            'payment': {'type': 'string', 'enum': ['paid'], 'nullable': True, 'minLength': 1},
            'notes': {'type': 'string'}}}
        spec = {'components': {'schemas': {'RecordCreate': request, 'Record': record}}}
        body = {'$ref': '#/components/schemas/RecordCreate'}
        response = {'allOf': [{'properties': {'data': {'$ref': '#/components/schemas/Record'}}}]}
        operation = {'operationId': 'createRecord',
                     'requestBody': {'content': {'application/json': {'schema': body}}},
                     'responses': {'201': {'content': {'application/json': {'schema': response}}}}}

        reduced = _request_schema(spec, operation)
        self.assertEqual(['name'], reduced['required'])
        self.assertEqual({
            'name': {'type': 'string'},
            'status': {'type': 'string', 'nullable': True, 'enum': ['active']},
            'kind': {'type': 'string', 'enum': ['a']},
            'payment': {'type': 'string', 'enum': ['paid'], 'nullable': True}
        }, reduced['properties'])

    def test_line_update_does_not_inherit_order_enums(self):
        line = {'type': 'object', 'properties': {'status': {'type': 'string'}}}
        order = {'properties': {'status': {'enum': ['paid']}, 'channel': {'enum': ['web']}}}
        spec = {'components': {'schemas': {'LineUpdate': line, 'Order': order}}}
        body = {'$ref': '#/components/schemas/LineUpdate'}
        response = {'$ref': '#/components/schemas/Order'}
        operation = {'operationId': 'updateOrderLine',
                     'requestBody': {'content': {'application/json': {'schema': body}}},
                     'responses': {'200': {'content': {'application/json': {'schema': response}}}}}

        self.assertEqual(line, _request_schema(spec, operation))
