/* FVSHRINK.REX - a picture at half its size in 16 colours, saved as a
   GEM IMG next to it (NAME_S.IMG).
     RX FVSHRINK C:\PICS\PHOTO.JPG [percent] [colours]                 */
parse arg pic pct cols .
if pic = '' then do; say 'RX FVSHRINK picture [percent] [colours]'; exit 5; end
if pct = '' then pct = 50
if cols = '' then cols = 16
options results
options failat 11
address 'FVIEW.1'
'OPEN' pic
if rc > 0 then do; say 'FView could not open' pic; exit 10; end
'INFO'; say 'Loaded:' result
'RESIZE' pct'% SMOOTH'; say 'Resized:' result
'REDUCE' cols; say 'Reduced:' result
dot = lastpos('.', pic)
if dot > lastpos('\', pic) then out = left(pic, dot - 1)
else out = pic
out = out'_S.IMG'
'SAVE "'out'"'
if rc = 0 then say 'Saved' out
else say 'Could not save' out
