'use strict';

// MarkdownString.appendText may encode ordinary spaces as HTML nonbreaking
// spaces. Compare the visible documentation, not that transport detail.
function documentationText(documentation) {
  return String(documentation?.value ?? documentation ?? '')
    .replace(/&nbsp;|&#160;|&#x[aA]0;|\u00a0/g, ' ');
}

module.exports = { documentationText };
