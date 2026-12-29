"Use an identity that is valid for localhost. Keep the copy that the
test deletes in the private directory of the test VM."
fix value: #TeapotSslTest value: #pemFile
    value: [ :source | source includesSubstring: 'FileLocator temp' ]
    value: 'pemFile
    ^ FileSystem disk workingDirectory / ''test-teapot-ssl.pem'''.
fix value: #TeapotSslTest value: #pemContent
    value: [ :source | source includesSubstring: 'BEGIN CERTIFICATE' ]
    value: 'pemContent
    ^ (OSEnvironment current at: ''PKG_TEAPOT_PEM'') asFileReference contents'.

"Check both the status and the response body over HTTPS."
fix value: #TeapotSslTest value: #testHttpsGet
    value: [ :source | (source includesSubstring: 'self skip.') and: [
        source includesSubstring: 'https://localhost:1443/ssl' ] ]
    value: 'testHttpsGet
    | client |
    client := ZnClient new.
    [ client timeout: 4; numberOfRetries: 0; url: ''https://localhost:1443/ssl''; get.
      self assert: client response isSuccess.
      self assert: client contents equals: ''secure'' ]
        ensure: [ client close ]'.
